#ifndef _WIN32
#include "monitor.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <elf.h>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <poll.h>
#include <sstream>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace std;
static fs::path xdg(const char *var, const char *fallback)
{
    if (auto v=getenv(var); v && *v=='/') return fs::path(v) / "StarveJIT";
    auto home = getenv("HOME");
    if (!home || !*home) throw runtime_error("Missing HOME");
    return fs::path(home) / fallback / "StarveJIT";
}
fs::path config_root() { return xdg("XDG_CONFIG_HOME", ".config"); }
fs::path cache_root() { return xdg("XDG_CACHE_HOME", ".cache"); }
fs::path executable() { return fs::read_symlink("/proc/self/exe"); }

namespace {
struct Stats {
    uint64_t start = 0, cpu = 0;
    unsigned status = 0;
    char state = 0;
};
Stats stats(const fs::path &proc)
{
    string line;
    if (!getline(ifstream(proc/"stat"),line)) return {};
    auto end = line.rfind(')');
    if (end == string::npos) return {};
    istringstream in(line.substr(end+1));
    Stats value;
    in >> value.state;
    string token;
    for (int i=4; i<=52 && (in >> token); ++i) {
        if (i==14 || i==15) value.cpu += strtoull(token.c_str(), nullptr, 10);
        if (i==22) value.start = strtoull(token.c_str(), nullptr, 10);
        if (i==52) value.status = unsigned(strtoul(token.c_str(), nullptr, 10));
    }
    return value;
}

string hex_bytes(const unsigned char *bytes, size_t n)
{
    ostringstream out;
    out << hex << setfill('0');
    for (size_t i=0; i<n; ++i) out << setw(2) << unsigned(bytes[i]);
    return out.str();
}

// ELF build IDs are notes in the loadable file. Read the program headers
// rather than relying on section names, which can be stripped.
void build_id(const string &path, DebugImage &image)
{
    ifstream file(path, ios::binary);
    Elf64_Ehdr eh{};
    if (!file.read(reinterpret_cast<char*>(&eh),sizeof(eh)) ||
        memcmp(eh.e_ident, ELFMAG, SELFMAG) || eh.e_ident[EI_CLASS]!=ELFCLASS64 ||
        eh.e_phnum>1024 || eh.e_phentsize!=sizeof(Elf64_Phdr)) return;
    for (unsigned i=0; i<eh.e_phnum; ++i) {
        Elf64_Phdr ph{};
        file.seekg(static_cast<streamoff>(eh.e_phoff + i*sizeof(ph)));
        if (!file.read(reinterpret_cast<char*>(&ph),sizeof(ph))) return;
        if (ph.p_type!=PT_NOTE || ph.p_filesz > 1024*1024) continue;
        vector<unsigned char> notes(ph.p_filesz);
        file.seekg(static_cast<streamoff>(ph.p_offset));
        if (!file.read(reinterpret_cast<char*>(notes.data()),static_cast<streamsize>(notes.size()))) return;
        size_t pos=0;
        while (pos+sizeof(Elf64_Nhdr)<=notes.size()) {
            Elf64_Nhdr note{};
            memcpy(&note,notes.data()+pos,sizeof(note));
            pos+=sizeof(note);
            const size_t desc=pos+((size_t(note.n_namesz)+3)&~size_t(3));
            if (desc+note.n_descsz>notes.size()) break;
            if (note.n_type==NT_GNU_BUILD_ID && note.n_namesz==4 && note.n_descsz &&
                !memcmp(notes.data()+pos,"GNU\0",4)) {
                auto bytes = notes.data()+desc;
                image.code_id=hex_bytes(bytes,note.n_descsz);
                unsigned char uuid[16]{};
                memcpy(uuid,bytes,min<size_t>(16,note.n_descsz));
                reverse(uuid,uuid+4); reverse(uuid+4,uuid+6); reverse(uuid+6,uuid+8);
                auto id=hex_bytes(uuid,16);
                image.debug_id=id.substr(0,8)+"-"+id.substr(8,4)+"-"+id.substr(12,4)+"-"+
                               id.substr(16,4)+"-"+id.substr(20);
                return;
            }
            pos=desc+((size_t(note.n_descsz)+3)&~size_t(3));
        }
    }
}

const char *signal_name(unsigned sig)
{
    switch(sig) {
    case SIGSEGV: return "SIGSEGV";
    case SIGILL: return "SIGILL";
    case SIGBUS: return "SIGBUS";
    case SIGABRT: return "SIGABRT";
    case SIGFPE: return "SIGFPE";
    default: return "Unknown signal";
    }
}

struct LinuxProcess final : Process {
    using Process::Process;
    fs::path proc = fs::path("/proc") / to_string(pid);
    fs::path telemetry_file;
    long hz = sysconf(_SC_CLK_TCK);
    uint64_t start = 0, last_tick = 0;
    int pidfd = -1;
    uint32_t result = 0;
    struct stat identity{};
    LogTail tail;
    bool was_ready = false;
    chrono::steady_clock::time_point next_maps{};
    map<string,DebugImage> images;
    struct Segment { uint64_t lo, hi; string path; };
    vector<Segment> segments;
    string mapping;
    ~LinuxProcess() override {
        if (page) munmap(const_cast<SJSharedTelemetry*>(page),4096);
        if (pidfd>=0) close(pidfd);
    }
    bool open(const fs::path &telemetry, Diagnostics &s) override {
        if (client || hz<=0) return false;
        auto first = stats(proc);
        if (!first.start) return false;
        auto name = fs::read_symlink(proc/"exe").filename();
#ifdef SJ_TEST_FIXTURES
        fixture = name=="sj_report_fixture";
#endif
        if (!fixture && name!="dontstarve_dedicated_server_nullrenderer_x64") return false;
#ifdef SYS_pidfd_open
        pidfd = int(syscall(SYS_pidfd_open,pid,0));
#endif
        start=first.start;
        if (stats(proc).start!=start) return false;
        timespec boot{}, real{};
        clock_gettime(CLOCK_BOOTTIME,&boot);
        clock_gettime(CLOCK_REALTIME,&real);
        started_ms=(real.tv_sec-boot.tv_sec)*1000+(real.tv_nsec-boot.tv_nsec)/1000000+start*1000/hz;
        if (!telemetry.empty()) {
            int fd=::open(telemetry.c_str(), O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
            if (fd>=0) {
                if (!fstat(fd,&identity) && S_ISREG(identity.st_mode) && identity.st_size==4096 &&
                    identity.st_uid==geteuid()) {
                    void *view=mmap(nullptr,4096,PROT_READ,MAP_SHARED,fd,0);
                    if (view!=MAP_FAILED) {
                        page=static_cast<const SJSharedTelemetry*>(view);
                        if (valid_page()) telemetry_file=telemetry;
                        else { munmap(view,4096); page=nullptr; }
                    }
                }
                close(fd);
            }
        }
        auto &sys=s.sys;
        sys.platform_tag="linux";
        sys.os_name="Linux";
        utsname info{};
        if (!uname(&info)) sys.os_build=info.release;
        string line;
        ifstream os("/etc/os-release");
        while (getline(os,line)) {
            if (line.find("PRETTY_NAME=")==0) istringstream(line.substr(12)) >> quoted(sys.os_version);
        }
        ifstream cpu("/proc/cpuinfo");
        while (getline(cpu,line)) {
            if (line.find("model name")==0 && line.find(": ")!=string::npos) {
                sys.cpu_model=line.substr(line.find(": ")+2);
                break;
            }
        }
        sys.logical_cpus=int(sysconf(_SC_NPROCESSORS_ONLN));
        sample(s,false);
        return true;
    }
    bool wait(unsigned millis) override {
        pollfd pfd{pidfd,POLLIN,0};
        int n=poll(&pfd,1,int(millis));
        if (n<0 && errno!=EINTR) throw runtime_error("Process wait failed");
        auto st=stats(proc);
        if (st.start!=start) return true;
        if (st.state=='Z' || st.state=='X') {
            int status = static_cast<int>(st.status);
            if (WIFEXITED(status)) {
                result = static_cast<uint32_t>(WEXITSTATUS(status));
            } else if (WIFSIGNALED(status)) {
                int sig = WTERMSIG(status);
                if (sig != SIGINT && sig != SIGTERM)
                    result = 128u + static_cast<uint32_t>(sig);
            }
            return true;
        }
        return n>0 && pfd.revents;
    }
    void update_maps() {
        ifstream file(proc/"maps");
        if (!file) return;
        map<string,DebugImage> found;
        vector<Segment> regions;
        string line, summary;
        while (getline(file,line)) {
            istringstream in(line);
            uint64_t lo,hi,off;
            char dash;
            string perm,dev,inode,path;
            if (!(in >> hex >> lo >> dash >> hi >> perm >> off >> dev >> inode) ||
                dash!='-' || hi<=lo || off>lo) continue;
            getline(in >> ws,path);
            if (perm.find('x')!=string::npos && summary.size()<256*1024) summary += line+"\n";
            if (path.empty() || path[0]!='/') continue;
            auto &img=found[path];
            if (img.type.empty()) {
                img.type="elf";
                img.code_file=fs::path(path).filename().string();
                img.image_addr=lo-off;
            }
            img.image_size=max(img.image_size,hi-img.image_addr);
            if (perm.find('x')!=string::npos) regions.push_back({lo,hi,path});
        }
        if (regions.empty() || stats(proc).start!=start) return;
        for (const auto &segment:regions) {
            auto &img=found[segment.path];
            auto prev=images.find(segment.path);
            if (prev!=images.end() && prev->second.image_addr==img.image_addr) {
                img.code_id=prev->second.code_id;
                img.debug_id=prev->second.debug_id;
            } else if (img.code_id.empty()) build_id(segment.path,img);
        }
        images=move(found);
        segments=move(regions);
        mapping=move(summary);
        next_maps=chrono::steady_clock::now()+chrono::seconds(10);
    }
    void sample(Diagnostics &s, bool exited) override {
        string key,unit;
        uint64_t size;
        ifstream mem("/proc/meminfo");
        while (mem >> key >> size >> unit) {
            if (key=="MemTotal:") s.sys.ram_bytes=size*1024;
            if (key=="MemAvailable:") { s.sys.avail_ram_bytes=size*1024; break; }
        }
        if (exited) {
            if (valid_page() && page->exit_recorded) result=page->exit_status;
            return;
        }
        auto st=stats(proc);
        if (st.start!=start) return;
        s.cpu_seconds=unsigned(st.cpu/hz);
        ifstream status(proc/"status");
        string line;
        while (getline(status,line)) {
            if (line.find("VmRSS:")==0) s.working_mib=unsigned(strtoull(line.c_str()+6,nullptr,10)>>10);
            if (line.find("VmHWM:")==0) s.peak_mib=unsigned(strtoull(line.c_str()+6,nullptr,10)>>10);
        }
        if (chrono::steady_clock::now()>=next_maps || (s.ready && !was_ready)) update_maps();
        was_ready=s.ready;
    }
    bool stalled(const Diagnostics &s) override {
        auto tick=s.telemetry.tick_count;
        bool stuck=s.ready && !s.paused && s.telemetry.valid && tick && last_tick==tick;
        last_tick=tick;
        return stuck;
    }
    void read_log(Diagnostics &s, bool exited) override {
        struct stat st{};
        if (stat(log.c_str(),&st) || !S_ISREG(st.st_mode) || st.st_mtim.tv_sec<0) return;
        // Coarse filesystems round mtimes down to whole seconds. Compare
        // at the file's precision, keeping the strict check for finer mtimes.
        auto modified=uint64_t(st.st_mtim.tv_sec)*1000 + st.st_mtim.tv_nsec/1000000;
        if (modified < (st.st_mtim.tv_nsec ? started_ms : started_ms/1000*1000)) return;
        if (uint64_t(st.st_size)<tail.offset) tail={};
        if (uint64_t(st.st_size)>tail.offset) {
            ifstream f(log, ios::binary);
            f.seekg(static_cast<streamoff>(tail.offset));
            char buf[16384];
            while (f && tail.offset<uint64_t(st.st_size)) {
                f.read(buf,sizeof(buf));
                tail.consume(s,buf,static_cast<size_t>(f.gcount()));
            }
        }
        if (exited) tail.end(s);
    }
    uint64_t log_offset() const override { return tail.offset; }
    void diagnose(Diagnostics &s, bool hang, bool exited) override {
        auto &site=s.native;
        if (!exited) update_maps();
        if (hang) {
            if (stats(proc).start != start) return;
            string out="Executable mappings\n"+mapping;
            error_code ec;
            for (const auto &task:fs::directory_iterator(proc/"task",ec)) {
                if (out.size()>=512*1024 || stats(proc).start!=start) break;
                ifstream f(task.path()/"stack");
                string stack, line;
                // Reading a kernel thread stack can require privileges even
                // after opening it. Keep the maps and the other threads.
                while (getline(f,line) && stack.size()<64*1024) stack += line+"\n";
                out+="\nThread "+task.path().filename().string()+"\n"+
                    (stack.empty() ? "[kernel stack unavailable]\n" : stack);
            }
            site.extra_attachment_name="linux-threads.txt";
            site.extra_attachment_text=move(out);
            return;
        }
        const auto &t=s.telemetry;
        if (!t.crash_recorded) return;
        site.pc=t.crash_rip;
        site.fault_addr=t.crash_fault_addr;
        site.reason=signal_name(t.crash_signal);
        auto addresses=t.crash_bt;
        if (site.pc && (addresses.empty() || addresses.front()!=site.pc))
            addresses.insert(addresses.begin(),site.pc);
        set<string> used;
        for (uint64_t addr:addresses) {
            if (!addr) continue;
            NativeFrame frame;
            frame.addr=addr;
            string range;
            if (!t.classify_code_addr(addr,frame.region,frame.module,range,frame.offset)) {
                for (const auto &seg:segments) {
                    if (addr<seg.lo || addr>=seg.hi) continue;
                    auto &img=images.at(seg.path);
                    frame.module=img.code_file;
                    frame.offset=addr-img.image_addr;
                    if (frame.module=="dontstarve_dedicated_server_nullrenderer_x64" ||
                        (fixture && frame.module=="sj_report_fixture")) frame.region="dst";
                    else if (frame.module=="libstarvejit.so" || frame.module=="libstarvejit_dst.so")
                        frame.region="starvejit";
                    else frame.region="external_module";
                    if (used.insert(seg.path).second) site.images.push_back(img);
                    break;
                }
            }
            if (site.frames.empty()) {
                site.region=frame.region;
                site.image=frame.module;
                site.offset=frame.offset;
                site.code_range=range;
            }
            site.frames.push_back(move(frame));
        }
    }
    uint32_t exit_code() const override { return result; }
    void cleanup() override {
        struct stat st{};
        if (!telemetry_file.empty() && !lstat(telemetry_file.c_str(),&st) &&
            st.st_dev==identity.st_dev && st.st_ino==identity.st_ino) unlink(telemetry_file.c_str());
    }
};
} // namespace

unique_ptr<Process> make_process(uint32_t pid, bool client, const fs::path &log)
{
    return make_unique<LinuxProcess>(pid,client,log);
}
#endif
