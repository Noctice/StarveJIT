// This disposable process exercises the observer without a game or a network DSN.
#include "../../dst/telemetry/sj_telemetry.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#include "../../dst/telemetry/sj_win_crash.h"
static bool no_dump;
static const wchar_t *dump_path=L"donotstarvetogether_client.dmp";
#define NOINLINE __declspec(noinline)
static bool oversized;
static bool invalid;
static bool synthetic_jit;
static uint32_t mock_trace_lookup(uint64_t, char *loc, size_t loc_sz)
{
    sj_telemetry_copy_str(loc, loc_sz, "scripts/jit_crash.lua:99");
    return 77;
}

static LONG WINAPI write_dump(EXCEPTION_POINTERS *error)
{
    if (no_dump) ExitProcess(error->ExceptionRecord->ExceptionCode);
    HANDLE f=CreateFileW(dump_path,GENERIC_READ|GENERIC_WRITE,0,
                          nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    MINIDUMP_EXCEPTION_INFORMATION info{GetCurrentThreadId(),error,FALSE};
    auto options=static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo|MiniDumpWithIndirectlyReferencedMemory);
    MiniDumpWriteDump(GetCurrentProcess(),GetCurrentProcessId(),f,options,&info,nullptr,nullptr);
    if (oversized) {
        SetFilePointer(f,16*1024*1024+1,nullptr,FILE_BEGIN);
        SetEndOfFile(f);
    }
    if (invalid) {
        DWORD written;
        ULONG64 flags=MiniDumpWithFullMemory;
        SetFilePointer(f,offsetof(MINIDUMP_HEADER,Flags),nullptr,FILE_BEGIN);
        WriteFile(f,&flags,sizeof(flags),&written,nullptr);
    }
    if (synthetic_jit) {
        // Change only the exception PC in this fixture's copy of its dump.
        DWORD n;
        MINIDUMP_HEADER header{};
        SetFilePointer(f,0,nullptr,FILE_BEGIN);
        ReadFile(f,&header,sizeof(header),&n,nullptr);
        for (ULONG i=0;i<header.NumberOfStreams;++i) {
            MINIDUMP_DIRECTORY d{};
            SetFilePointer(f,LONG(header.StreamDirectoryRva+i*sizeof(d)),nullptr,FILE_BEGIN);
            ReadFile(f,&d,sizeof(d),&n,nullptr);
            if (d.StreamType==ExceptionStream) {
                ULONG64 pc=0x11000042;
                SetFilePointer(f,LONG(d.Location.Rva+offsetof(MINIDUMP_EXCEPTION_STREAM,ExceptionRecord)
                                    +offsetof(MINIDUMP_EXCEPTION,ExceptionAddress)),nullptr,FILE_BEGIN);
                WriteFile(f,&pc,sizeof(pc),&n,nullptr);
                break;
            }
        }
    }
    CloseHandle(f);
    return EXCEPTION_EXECUTE_HANDLER;
}
static void delay(unsigned ms) { Sleep(ms); }
#else
#include "../../dst/telemetry/sj_linux_crash.h"
#include <sys/mman.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/stat.h>
#define NOINLINE __attribute__((noinline))
static void delay(unsigned ms) { usleep(ms*1000); }
static void prior(int sig) { _exit(sig==SIGABRT ? 73 : 74); }
#endif

NOINLINE void test_access_violation(volatile int *target) { *target=1; }
NOINLINE int test_native_caller(volatile int *target) {
    test_access_violation(target);
    return *target;
}

int main(int argc, char **argv)
{
    if (argc!=3) return 2;
    std::string mode=argv[1];
#ifdef _WIN32
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    if (const wchar_t *extra_dll = _wgetenv(L"SJ_TEST_LOAD_DLL")) {
        if (*extra_dll) LoadLibraryW(extra_dll);
    }
    DWORD pid=GetCurrentProcessId();
    HANDLE file=CreateFileW(L"telemetry.bin",GENERIC_WRITE|GENERIC_READ,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,CREATE_ALWAYS,0,nullptr);
    HANDLE map=CreateFileMappingW(file,nullptr,PAGE_READWRITE,0,4096,nullptr);
    auto page=static_cast<SJSharedTelemetry*>(MapViewOfFile(map,FILE_MAP_WRITE,0,0,4096));
    if (!page) return 3;
    page->exe_base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    page->is_client=std::string(argv[2])=="client";
#else
    rlimit limits{0,0};
    setrlimit(RLIMIT_CORE,&limits);
    auto pid=getpid();
    int file=open("telemetry.bin",O_RDWR|O_CREAT|O_TRUNC,0600);
    if (file<0 || ftruncate(file,4096)) return 3;
    auto page=static_cast<SJSharedTelemetry*>(mmap(nullptr,4096,PROT_READ|PROT_WRITE,MAP_SHARED,file,0));
    close(file);
    if (page==MAP_FAILED) return 3;
    g_sj_telem=page;
    if (mode=="chain") signal(SIGABRT,prior);
    sj_telemetry_install_signals_linux();
#endif
    page->magic=SJ_TELEMETRY_MAGIC;
    page->version=SJ_TELEMETRY_VERSION;
    page->pid=pid;
    page->tick_count=1;
    page->jit_requested=1;
    page->own_alloc=1;
    page->mjit_enabled=1;
    page->mjit_active=1;
    page->gc_total_bytes=123u*1024*1024;
    page->mcode_total_bytes=8192;
    page->mcode_free_bytes=2048;
    page->jit_flags=123;
    page->traces_compiled=444;
    page->live_traces=234;
    page->traces_aborted=8;
    page->traces_flushed=2;
    page->last_trace_no=42;
    page->last_abort_code=7;
    page->mjit_compiled_funcs=31;
    page->mjit_failed_funcs=2;
    page->mjit_mcode_bytes=4096;
    page->mjit_arenas=1;
    sj_telemetry_copy_str(page->engine_version,sizeof(page->engine_version),SJ_RELEASE);
    sj_telemetry_copy_str(page->dst_build,sizeof(page->dst_build),"765779");
    sj_telemetry_copy_str(page->last_trace_loc,sizeof(page->last_trace_loc),"scripts/fixture.lua:42");
    sj_telemetry_copy_str(page->active_patches,sizeof(page->active_patches),"fixture,bridge");
    sj_telemetry_copy_str(page->starvejit_log_path,sizeof(page->starvejit_log_path),"injector.log");
    for (unsigned i=1;i<=4;++i) sj_telemetry_add_range(page,0x10000000+i*0x1000000,4096,i);
    printf("%u\n",unsigned(pid));
    fflush(stdout);
#ifdef _WIN32
    {
        HANDLE in_h = GetStdHandle(STD_INPUT_HANDLE);
        for (;;) {
            DWORD avail = 0;
            if (!PeekNamedPipe(in_h, nullptr, 0, nullptr, &avail, nullptr)) break;
            if (avail > 0) break;
            Sleep(60);
            ++page->tick_count;
        }
    }
#else
    pollfd input{STDIN_FILENO,POLLIN,0};
    while (poll(&input,1,60)==0) ++page->tick_count;
#endif
    if (getchar()==EOF) return 4;
    if (mode=="startup_cold") {
        page->tick_count=0;
        page->traces_compiled=0;
        return 42;
    }
    if (mode=="startup") return 42;
    if (mode=="exit_one") return 1;
    if (mode=="hang" || mode=="paused" || mode=="assert") {
#ifdef _WIN32
        if (mode=="hang" && page->is_client) CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"SJTest",
            WS_POPUP|WS_VISIBLE,-100,-100,1,1,nullptr,nullptr,nullptr,nullptr);
#endif
        delay(2350);
    }
    if (mode=="ticks") {
        for (int i=0; i<18; ++i) {
            ++page->tick_count;
            delay(100);
        }
    }
    if (mode=="panic")
        sj_telemetry_copy_str(page->panic_msg,sizeof(page->panic_msg),"unprotected Lua call");
#ifdef _WIN32
    oversized=mode=="large";
    invalid=mode=="full";
    synthetic_jit=mode=="jit1";
    SetUnhandledExceptionFilter(write_dump);
    g_sj_telem=page;
    g_sj_exception_observer=AddVectoredExceptionHandler(0,sj_observe_exception);
    if (!g_sj_exception_observer) return 5;
    if (mode=="handled") {
        // A recovered first-chance exception must not cause a report.
        CONTEXT ctx{};
        RtlCaptureContext(&ctx);
        EXCEPTION_RECORD record{};
        record.ExceptionCode=EXCEPTION_ACCESS_VIOLATION;
        EXCEPTION_POINTERS ep{&record,&ctx};
        return sj_observe_exception(&ep)==EXCEPTION_CONTINUE_SEARCH ? 0 : 6;
    }
    if (mode=="exit_0409") ExitProcess(0xc0000409u);
    if (mode=="exit_0005") ExitProcess(0xc0000005u);
    if (mode=="exit_hang") ExitProcess(0xcfffffffu);
    if (mode=="nested_veh") {
        CONTEXT c1{}, c2{};
        RtlCaptureContext(&c1);
        c1.Rip=0x11000042;
        c1.Rax=0x1111;
        EXCEPTION_RECORD r1{};
        r1.ExceptionCode=EXCEPTION_ACCESS_VIOLATION;
        r1.NumberParameters=2;
        r1.ExceptionInformation[0]=0;
        r1.ExceptionInformation[1]=0xdead;
        EXCEPTION_POINTERS ep1{&r1,&c1};
        sj_observe_exception(&ep1);

        RtlCaptureContext(&c2);
        c2.Rip=0x22000084;
        c2.Rax=0x2222;
        EXCEPTION_RECORD r2{};
        r2.ExceptionCode=EXCEPTION_ACCESS_VIOLATION;
        r2.NumberParameters=2;
        r2.ExceptionInformation[0]=1;
        r2.ExceptionInformation[1]=0xbeef;
        EXCEPTION_POINTERS ep2{&r2,&c2};
        sj_observe_exception(&ep2);
        ExitProcess(EXCEPTION_ACCESS_VIOLATION);
    }
    if (mode=="jit_live" || mode=="jit_overflow") {
        no_dump=true;
        g_sj_trace_lookup=mock_trace_lookup;
        unsigned char *code=static_cast<unsigned char *>(
            VirtualAlloc(nullptr,4096,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));
        if (!code) return 7;
        /* mov rax, 0x1234; mov eax, [rax]; ret */
        static const unsigned char insns[] = {
            0x48, 0xb8, 0x34, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x8b, 0x00,
            0xc3
        };
        memcpy(code+0x40, insns, sizeof(insns));
        if (mode=="jit_overflow") {
            /* Fill all 64 range slots with dummy ranges (none covering code),
             * simulating >8 MiB (>64 slabs) mcode overflow like STARVEJIT-1Z. */
            page->num_ranges=0;
            for (unsigned i=0; i<SJ_TELEMETRY_MAX_RANGES; ++i)
                sj_telemetry_add_range(page, 0x20000000ULL + i*0x20000ULL, 4096, SJ_RANGE_TRACE_MCODE);
        } else {
            sj_telemetry_add_range(page,reinterpret_cast<uintptr_t>(code),4096,SJ_RANGE_TRACE_MCODE);
        }
        auto fn=reinterpret_cast<int(*)()>(code+0x40);
        return fn();
    }
    no_dump=mode=="nodump";
    if (mode=="master") dump_path=L"donotstarvetogether_master.dmp";
    if (mode=="caves") dump_path=L"donotstarvetogether_caves.dmp";
    if (mode=="named") dump_path=L"custom shard.dmp";
    if (mode=="outside") dump_path=L"..\\other.dmp";
    if (mode=="av" || mode=="master" || mode=="caves" || mode=="named" || mode=="outside" ||
        oversized || invalid || synthetic_jit || no_dump) {
        volatile uintptr_t address=0;
        return test_native_caller(reinterpret_cast<volatile int *>(address));
    }
    if (mode=="divide") RaiseException(EXCEPTION_INT_DIVIDE_BY_ZERO,EXCEPTION_NONCONTINUABLE,0,nullptr);
#else
    if (mode=="jit_overflow") {
        page->num_ranges=0;
        for (unsigned i=0; i<SJ_TELEMETRY_MAX_RANGES; ++i)
            sj_telemetry_add_range(page, 0x20000000ULL + i*0x20000ULL, 4096, SJ_RANGE_TRACE_MCODE);
        page->crash_signal=SIGSEGV;
        page->crash_rip=0x19000042;
        page->crash_trace_no=5681;
        sj_telemetry_copy_str(page->crash_trace_loc,sizeof(page->crash_trace_loc),
                              "../mods/workshop-2886753796/modinfo.lua:71");
        page->crash_bt[0]=page->crash_rip;
        page->crash_bt[1]=reinterpret_cast<uintptr_t>(&test_native_caller);
        page->crash_bt_len=2;
        page->crash_recorded=1;
    } else if (mode.rfind("jit",0)==0) {
        unsigned index=unsigned(mode.back()-'0');
        page->crash_signal=SIGSEGV;
        page->crash_rip=0x10000042+index*0x1000000;
        page->crash_bt[0]=page->crash_rip;
        page->crash_bt[1]=reinterpret_cast<uintptr_t>(&test_native_caller);
        page->crash_bt_len=2;
        page->crash_recorded=1;
    }
    if (mode=="abort" || mode=="chain") raise(SIGABRT);
    if (mode=="divide") raise(SIGFPE);
    if (mode=="av") {
        volatile uintptr_t address=0;
        return test_native_caller(reinterpret_cast<volatile int *>(address));
    }
#endif
    return 0;
}
