// One independent observer per game process. The VM never performs network I/O.
#include "monitor.hpp"
#include "transport.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>
#ifndef _WIN32
#include <sys/stat.h>
#endif

using namespace std;

string hexadecimal(uint64_t number, int width)
{
    char out[40];
    snprintf(out, sizeof(out), "0x%0*llx", width, static_cast<unsigned long long>(number));
    return out;
}

bool reporting_enabled()
{
    if (auto var = getenv("STARVEJIT_REPORTS")) {
        string setting = var;
        for (auto &ch : setting) ch = char(tolower(static_cast<unsigned char>(ch)));
        if (setting == "0" || setting == "off" || setting == "false" || setting == "no") return false;
        if (setting == "1" || setting == "on" || setting == "true" || setting == "yes") return true;
    }
    return !fs::exists(config_root() / "reporting.disabled");
}

int set_enabled(bool enabled)
{
    auto dir = config_root();
    auto marker = dir / "reporting.disabled";
    if (enabled) fs::remove(marker);
    else {
        fs::create_directories(dir);
        if (!(ofstream(marker) << "disabled\n")) return 1;
    }
    return 0;
}

void LogTail::consume(Diagnostics &s, const char *buf, size_t size)
{
    offset += size;
    for (size_t i=0; i<size; ++i) {
        if (buf[i] == '\n') {
            if (!discard_line) s.parse(partial);
            partial.clear();
            discard_line = false;
        } else if (!discard_line && buf[i] != '\r') {
            if (partial.size() < FoldedLog::kMaxTailBytes) partial += buf[i];
            else {
                // An unbroken line larger than the whole retained log cannot
                // evict its startup header or be parsed as a new log record.
                s.log.push("", partial);
                partial.clear();
                discard_line = true;
            }
        }
    }
}

void LogTail::end(Diagnostics &s)
{
    if (!partial.empty()) s.parse(partial);
    partial.clear();
}

bool Process::valid_page() const
{
    return page && page->magic == SJ_TELEMETRY_MAGIC && page->version == SJ_TELEMETRY_VERSION
        && page->pid == pid && page->is_client == unsigned(client);
}

template<size_t N> static string field(const char (&buf)[N])
{
    return string(buf, find(buf, buf + N, '\0'));
}

void Process::snapshot(Diagnostics &s) const
{
    if (!valid_page()) return;
    const auto &p = *page;
    SJSharedTelemetry snap{};
    bool consistent = false;
    for (int attempt = 0; attempt < 8; ++attempt) {
        uint32_t seq1 = sj_telem_load_acquire_u32(&p.seq);
        if (seq1 & 1u) {
            sj_telem_cpu_pause();
            continue;
        }
        memcpy(static_cast<void *>(&snap), static_cast<const void *>(&p), sizeof(snap));
        sj_telem_fence_acquire();
        uint32_t seq2 = sj_telem_load_acquire_u32(&p.seq);
        if (seq1 == seq2) {
            consistent = true;
            break;
        }
        sj_telem_cpu_pause();
    }
    auto &t = s.telemetry;
    if (!consistent) {
        // Never import torn live VM telemetry; wait for the next poll unless
        // a fatal crash was recorded (target may have faulted mid-write).
        if (!sj_telem_load_acquire_u32(&p.crash_recorded))
            return;
        memcpy(static_cast<void *>(&snap), static_cast<const void *>(&p), sizeof(snap));
    }
#define COPY(key) t.key = snap.key
    if (consistent || !t.valid) {
        // Immutable init metadata (populated once before the reporter starts).
        COPY(pid); COPY(is_client); COPY(jit_requested); COPY(own_alloc); COPY(auto_gc);
        COPY(exe_base); COPY(self_base);
        t.engine_version = field(snap.engine_version);
        t.dst_build = field(snap.dst_build);
        t.active_patches = field(snap.active_patches);
        t.starvejit_log_path = field(snap.starvejit_log_path);
    }
    if (consistent) {
        t.valid = true;
        COPY(mjit_enabled); COPY(mjit_active); COPY(tick_count);
        COPY(lua_states_created); COPY(gc_total_bytes); COPY(mcode_total_bytes); COPY(mcode_free_bytes);
        COPY(traces_compiled); COPY(traces_aborted); COPY(traces_flushed); COPY(live_traces);
        COPY(jit_flags); COPY(last_trace_no); COPY(last_abort_code); COPY(mjit_compiled_funcs);
        COPY(mjit_failed_funcs); COPY(mjit_mcode_bytes); COPY(mjit_arenas);
        t.last_trace_loc = field(snap.last_trace_loc);
        t.panic_msg = field(snap.panic_msg);
        const uint32_t n = snap.num_ranges;
        t.ranges.assign(snap.ranges, snap.ranges + min(n, SJ_TELEMETRY_MAX_RANGES));
    }
    if (snap.crash_recorded
#ifdef _WIN32
        && exit_code() && snap.crash_signal == exit_code()
#endif
    ) {
        t.crash_recorded = true;
        if (!consistent && t.ranges.empty() && snap.num_ranges <= SJ_TELEMETRY_MAX_RANGES) {
            t.ranges.reserve(snap.num_ranges);
            for (uint32_t i = 0; i < snap.num_ranges; ++i) {
                if (snap.ranges[i].base && snap.ranges[i].size)
                    t.ranges.push_back(snap.ranges[i]);
            }
        }
        COPY(crash_signal); COPY(crash_si_code); COPY(crash_fault_addr);
        COPY(crash_rip); COPY(crash_rsp); COPY(crash_rbp);
        t.crash_bt.assign(snap.crash_bt, snap.crash_bt + min(snap.crash_bt_len, SJ_TELEMETRY_MAX_BT));
        t.crash_has_regs = snap.crash_has_regs != 0;
        if (t.crash_has_regs)
            copy(snap.crash_regs, snap.crash_regs + SJ_TELEMETRY_NUM_REGS, t.crash_regs);
        uint32_t mlen = min(snap.crash_mcode_len, SJ_TELEMETRY_MAX_MCODE);
        t.crash_mcode.assign(snap.crash_mcode, snap.crash_mcode + mlen);
        t.crash_mcode_off = snap.crash_mcode_off;
        COPY(crash_trace_no);
        t.crash_trace_loc = field(snap.crash_trace_loc);
    }
#undef COPY
}

static string injector_log(const TelemetrySnapshot &t)
{
    if (t.starvejit_log_path.empty()) return {};
    auto path = fs::u8path(t.starvejit_log_path);
    error_code ec;
    if (!fs::is_regular_file(path,ec)) return {};
    ifstream f(path, ios::binary);
    if (!f) return {};
    string prefix = "[StarveJIT pid=" + to_string(t.pid) + "]";
    string line;
    FoldedLog lines;
    while (getline(f, line)) {
        if (line.compare(0,prefix.size(),prefix)) continue;
        if (line.back() == '\r') line.pop_back();
        lines.push("", line);
    }
    return lines.render(64 * 1024);
}

static uint64_t now_ms()
{
    return chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now().time_since_epoch()).count();
}

// Non-0x symbolic/prefixed exit code tokens so Sentry's server-side hex
// scrubber never collapses distinct no-dump exit codes into "<hex>".
static string exit_fingerprint_token(uint32_t code)
{
    switch (code) {
    case 0xc0000005u: return "STATUS_ACCESS_VIOLATION";
    case 0xc0000006u: return "STATUS_IN_PAGE_ERROR";
    case 0xc000001du: return "STATUS_ILLEGAL_INSTRUCTION";
    case 0xc0000094u: return "STATUS_INTEGER_DIVIDE_BY_ZERO";
    case 0xc0000096u: return "STATUS_PRIVILEGED_INSTRUCTION";
    case 0xc00000fdu: return "STATUS_STACK_OVERFLOW";
    case 0xc0000374u: return "STATUS_HEAP_CORRUPTION";
    case 0xc0000409u: return "STATUS_STACK_BUFFER_OVERRUN";
    case 0xcfffffffu: return "STATUS_APPLICATION_HANG";
    default: break;
    }
    char out[24];
    snprintf(out, sizeof(out), "exit-%08x", unsigned(code));
    return out;
}

static string native_key(const NativeSite &site, const TelemetrySnapshot &t,
                         const string &role, uint32_t code, const string &fallback)
{
    if (site.region == "jit_trace_mcode" || site.region == "jit_mjit" || site.region == "jit_estub") {
        if (!t.crash_trace_loc.empty()) return site.region + ":" + t.crash_trace_loc;
        return site.region + ":" + role;
    }
    if (!site.region.empty() && site.region != "unknown" &&
        (site.dump.empty() || site.region != "external_module"))
        return site.region + ":" + site.image + "+" + hexadecimal(site.offset);
    if (!site.dump.empty()) return "{{ default }}";
    if (code) return role + ":" + exit_fingerprint_token(code);
    if (!fallback.empty() && fallback.rfind("0x", 0) != 0) return role + ":" + fallback;
    return role + ":unknown-crash";
}

static int monitor(Process &process, const fs::path &telemetry)
{
    if (!reporting_enabled()) return 0;
    Diagnostics s;
    s.role = process.client ? "client" : "server";
    if (process.log.filename() != s.role + "_log.txt") return 2;
    s.jit = process.jit ? "ON" : "OFF";
    if (!process.client) {
        s.session = "dedicated";
        auto shard = process.log.parent_path().filename();
        if (shard == "Master" || shard == "Caves") s.shard = shard.string();
    }
    if (!process.open(telemetry, s)) return 2;
    const bool development = getenv("SENTRY_ENVIRONMENT") &&
        string_view(getenv("SENTRY_ENVIRONMENT")) == "development";
    string dsn;
    auto env_dsn = getenv("SENTRY_DSN");
    auto file = executable().parent_path() / "dsn.txt";
    if (development && env_dsn && *env_dsn) dsn = env_dsn;
    else if (fs::exists(file)) ifstream(file) >> dsn;
    else if (env_dsn && *env_dsn) dsn = env_dsn;
    auto cache = cache_root() / (development ? "development" : "production") / "cache";
    if (!init_reporting(dsn, cache, development)) {
        process.cleanup();
        return 3;
    }

    Delivery delivery;
    const auto begin = now_ms();
    const unsigned grace = process.fixture ? 800 : 3000;
    uint64_t lua_since = 0, terminal_since = 0, stalled_since = 0, last_log_offset = 0;
    set<pair<string,string>> sent;
    auto emit = [&](const string &kind, const string &msg, const string &key, const LuaFault *lua=nullptr) {
        if ((lua && s.sent_lua_keys.size() >= 6) || sent.size() >= 8 ||
            sent.count({kind,key}) || !reporting_enabled()) return;
        process.snapshot(s);
        s.starvejit_log = injector_log(s.telemetry);
        if (!delivery.send(s, kind, msg, key, unsigned((now_ms()-begin)/1000), lua)) return;
        sent.emplace(kind,key);
        if (lua) s.sent_lua_keys.insert(key);
    };
    auto flush_lua = [&] {
        s.finish_trace();
        for (const auto &fault : s.pending)
            emit("LuaError", fault.reason(), fault.fingerprint_key(), &fault);
        // Keep quota overflow for a later terminal event. It has never
        // been sent, and finish_trace already bounds and merges this list.
        s.pending.erase(remove_if(s.pending.begin(),s.pending.end(),[&](const LuaFault &fault) {
            return s.sent_lua_keys.count(fault.fingerprint_key());
        }),s.pending.end());
        lua_since = 0;
    };

    for (;;) {
        bool exited = process.wait(process.fixture ? 50 : 1000);
        if (!reporting_enabled()) {
            // Keep no queued data moving after opt-out. Only wait for cleanup.
            while (!exited) exited = process.wait(1000);
            break;
        }
        process.read_log(s, exited);
        uint64_t cur_log_offset = process.log_offset();
        bool log_grew = cur_log_offset != last_log_offset;
        last_log_offset = cur_log_offset;
        process.snapshot(s);
        process.sample(s, exited);
        auto now = now_ms();
        if (exited || s.dump_written || !s.assertion.empty() || s.telemetry.crash_recorded) {
            if (!terminal_since) terminal_since = now;
            if (!exited && now-terminal_since < grace) continue;
            uint32_t code = process.exit_code();
#ifdef SJ_TEST_FIXTURES
            if (exited && code == 1u) {
                if (const char *forced = getenv("SJ_TEST_EXIT_CODE"))
                    code = static_cast<uint32_t>(strtoul(forced, nullptr, 0));
            }
#endif
            if (code) s.exit_code = hexadecimal(code,8);
            process.diagnose(s, false, exited);
            auto &site = s.native;
#ifdef _WIN32
            if (!exited && s.assertion.empty() &&
                (s.dump_written || s.telemetry.crash_recorded) &&
                site.dump.empty() && site.status != "too-large" &&
                now - terminal_since < (process.fixture ? 4000u : 30000u)) {
                site = {};
                continue;
            }
#endif
            s.finish_trace();
            if (!s.assertion.empty()) {
                string key = s.assertion_site == "unknown" ? normalize_for_fingerprint(s.assertion) : s.assertion_site;
                if (!s.last_asset.empty()) key += " " + s.last_asset;
                emit("DSTAssertion",s.assertion,key);
            } else if (code == 0xcfffffffu && site.dump.empty() && !s.dump_written && !s.telemetry.crash_recorded) {
                emit("GameHang","Application hang terminated (0xcfffffff)",s.role+":STATUS_APPLICATION_HANG");
            } else if (!site.reason.empty() || s.dump_written || s.telemetry.crash_recorded ||
                       ((code & 0xc0000000u)==0xc0000000u && code!=0xc000013au && code!=0xcfffffffu && code!=0xffffffffu)) {
                string msg = !site.reason.empty() ? site.reason : code ? s.exit_code : "DST crash dump";
                emit("NativeCrash",msg,native_key(site,s.telemetry,s.role,code,msg));
            } else if (!s.pending.empty() && s.sent_lua_keys.size()<6) flush_lua();
            else if (!s.shutting_down && !(s.teardown_done && code == 1u) &&
                     !(!process.client && code == 6u && !s.sent_lua_keys.empty()) &&
                     code && code!=0xc000013au) {
                bool active = s.ready ||
                    (s.log.empty() && s.telemetry.valid &&
                     (s.telemetry.tick_count > 10 || s.telemetry.traces_compiled > 100));
                string msg = string(active ? "In game " : "At startup ") + s.exit_code;
                string key = s.role + ":" + (active ? "in-game:" : "startup:") + exit_fingerprint_token(code);
                emit("UnexpectedExit",msg,key);
            }
            if (!exited) while (!process.wait(1000)) {}
            break;
        }
        if (s.has_lua() && s.sent_lua_keys.size()<6) {
            if (!lua_since) lua_since = now;
            if (now-lua_since >= grace) flush_lua();
        }
        bool loading_phase = s.phase == "Loading world" || s.phase == "LOAD BE" || s.phase == "LOADING LUA";
        unsigned cur_hang_limit = process.fixture ? 800u :
            (process.client ? (loading_phase ? 180000u : 60000u) : 90000u);
        if (log_grew) {
            stalled_since = 0;
        } else if (!sent.count({"GameHang","unresponsive"}) &&
                   (!process.client || now-begin >= (process.fixture ? 100u : 90000u)) &&
                   process.stalled(s)) {
            if (!stalled_since) stalled_since = now;
            if (now-stalled_since >= cur_hang_limit) {
                s.hang_seconds = unsigned((now-stalled_since+999)/1000);
                process.diagnose(s, true, false);
                emit("GameHang",process.client ? "Window stopped responding" : "Server ticks stopped","unresponsive");
                s.native = {}; // never reuse a hang dump for a later crash
            }
        } else stalled_since = 0;
    }
    process.cleanup();
    return 0;
}

static int run(const vector<fs::path> &args)
{
#ifdef _WIN32
    if (args.size()==1) return configure();
#endif
    if (args.size()==2) {
        if (args[1]=="--enable") return set_enabled(true);
        if (args[1]=="--disable") return set_enabled(false);
        if (args[1]=="--status") {
            puts(reporting_enabled() ? "enabled" : "disabled");
            return 0;
        }
    }
    if ((args.size()!=6 && args.size()!=7) || args[1]!="--watch" ||
        (args[4]!="client" && args[4]!="server") || (args[5]!="on" && args[5]!="off")) return 2;
    uint32_t pid = 0;
    auto value = args[2].string();
    auto parsed = from_chars(value.data(),value.data()+value.size(),pid);
    if (!pid || parsed.ec != errc() || parsed.ptr != value.data()+value.size()) return 2;
    auto p = make_process(pid,args[4]=="client",args[3]);
    p->jit = args[5]=="on";
    return monitor(*p,args.size()==7 ? args[6] : fs::path{});
}

#ifdef _WIN32
int wmain(int argc, wchar_t **argv)
#else
int main(int argc, char **argv)
#endif
try {
#ifndef _WIN32
    umask(0077);
#endif
    return run(vector<fs::path>(argv,argv+argc));
} catch (const exception &error) {
    fprintf(stderr,"StarveJIT reporter: %s\n",error.what());
    return 5;
}
