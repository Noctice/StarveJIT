// A separate process observes one DST lifetime. It never replaces Klei's
// exception handler or requires access to the game's address space.
#include "report.hpp"
#include <windows.h>
#include <objbase.h>
#include <dbghelp.h>
#include <psapi.h>
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <regex>
#include <set>
#include <string_view>

using namespace std;

struct Handle {
    HANDLE h;
    ~Handle() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};

static fs::path settings_dir()
{
    auto root = _wgetenv(L"LOCALAPPDATA");
    if (!root || !*root) throw runtime_error("Missing LOCALAPPDATA");
    return fs::path(root) / "StarveJIT";
}

static bool consent()
{
    if (auto value = getenv("STARVEJIT_REPORTS")) return string_view(value) == "1";
    return fs::is_regular_file(settings_dir() / "reporting.enabled");
}

// The original marker ("1") only ever authorized filtered diagnostics.
static bool include_dumps()
{
    if (auto value = getenv("STARVEJIT_REPORT_DUMPS")) return string_view(value) == "1";
    if (getenv("STARVEJIT_REPORTS")) return false;
    string mode;
    ifstream(settings_dir() / "reporting.enabled") >> mode;
    return mode == "minidump";
}

static int configure()
{
    auto dir = settings_dir();
    auto marker = dir / "reporting.enabled";
    int choice = MessageBoxW(nullptr,
        L"自动向 StarveJIT 的 Sentry 项目发送崩溃、Lua 错误和卡死诊断？\n"
        L"包含硬件型号、系统与游戏版本、工坊模组 ID 和版本、筛选后的日志与代码位置。"
        L"基本报告不发送原始日志或内存转储。下一步可选择附加小型转储。\n"
        L"发送失败的报告会在本地缓存并重试。选择“否”关闭，取消则保持原设置。\n\n"
        L"Automatically send crash, Lua error and hang reports to StarveJIT on Sentry? "
        L"Reports include hardware, system and game versions, Workshop IDs and versions, "
        L"filtered logs and code locations. Optional minidumps are a separate choice. "
        L"Failed sends are cached for retry. Choose No to disable, Cancel to keep settings.",
        L"StarveJIT · Diagnostic reports / 故障上报", MB_YESNOCANCEL | MB_DEFBUTTON3);
    if (choice == IDYES) {
        int detail = MessageBoxW(nullptr,
            L"附加本次及以后崩溃的 Windows 小型转储，供 Sentry 分析各线程调用栈？\n"
            L"转储可能含有内存片段、私人信息和本机路径，并会在断网时暂存。"
            L"“是”开启详细报告，“否”仅发送基本报告，“取消”保留原设置。\n\n"
            L"Include Windows minidumps with future crash reports for thread stack analysis? "
            L"Dumps may contain memory fragments, private information and local paths, and may "
            L"be cached while offline. Yes: detailed reports. No: basic reports. Cancel: keep current settings.",
            L"StarveJIT · Minidumps / 小型转储", MB_YESNOCANCEL | MB_DEFBUTTON2);
        if (detail != IDYES && detail != IDNO) return 0;
        fs::create_directories(dir);
        if (!(ofstream(marker) << (detail == IDYES ? "minidump\n" : "1\n"))) return 1;
    } else if (choice == IDNO) {
        fs::remove(marker);
    }
    return 0;
}

static string hexcode(unsigned long long code)
{
    char buf[32];
    snprintf(buf, sizeof(buf), "0x%08llx", code);
    return buf;
}

// Validate and copy from the same read-only mapping. The SDK must never reopen
// the path later, when a new session might already have replaced the dump.
static string dump_site(const fs::path &path, FILETIME start, DWORD pid, NativeSite &site,
                        bool detailed)
{
    Handle file{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    FILETIME time{};
    LARGE_INTEGER size{};
    if (file.h == INVALID_HANDLE_VALUE || !GetFileTime(file.h, nullptr, nullptr, &time)
        || CompareFileTime(&time, &start) < 0 || !GetFileSizeEx(file.h, &size)
        || size.QuadPart < 32 || size.QuadPart > (64LL << 20)) return {};
    Handle map{CreateFileMappingW(file.h, nullptr, PAGE_READONLY, 0, 0, nullptr)};
    if (!map.h) return {};
    auto base = static_cast<BYTE *>(MapViewOfFile(map.h, FILE_MAP_READ, 0, 0, 0));
    if (!base) return {};
    struct Unmap { BYTE *base; ~Unmap() { UnmapViewOfFile(base); } } guard{base};
    const auto bytes = static_cast<size_t>(size.QuadPart);
    auto get = [&](size_t pos, size_t n) -> const BYTE * {
        return pos <= bytes && n <= bytes - pos ? base + pos : nullptr;
    };
    // Use bounded copies: a crash can leave the last stream incomplete.
    MINIDUMP_HEADER header{};
    memcpy(&header, base, sizeof(header));
    if (header.Signature != MINIDUMP_SIGNATURE || header.NumberOfStreams > 128) return {};
    auto stream = [&](ULONG type, size_t need) -> const BYTE * {
        for (unsigned i = 0; i < header.NumberOfStreams; ++i) {
            MINIDUMP_DIRECTORY entry{};
            auto p = get(header.StreamDirectoryRva + i * sizeof(entry), sizeof(entry));
            if (!p) return nullptr;
            memcpy(&entry, p, sizeof(entry));
            if (entry.StreamType == type && entry.Location.DataSize >= need)
                return get(entry.Location.Rva, entry.Location.DataSize);
        }
        return nullptr;
    };
    MINIDUMP_MISC_INFO misc{};
    MINIDUMP_EXCEPTION_STREAM exc{};
    auto m = stream(MiscInfoStream, sizeof(misc));
    auto e = stream(ExceptionStream, sizeof(exc));
    if (!m || !e) return {};
    memcpy(&misc, m, sizeof(misc));
    if (!(misc.Flags1 & MINIDUMP_MISC1_PROCESS_ID) || misc.ProcessId != pid) return {};
    memcpy(&exc, e, sizeof(exc));
    site.status = "location-only";
    if (detailed) {
        // Admit normal small dumps and Klei's thread/module metadata flags.
        // Reject full memory, heap segments and dumps without usable stacks.
        constexpr ULONG64 supported = MiniDumpWithThreadInfo | MiniDumpWithModuleHeaders |
                                      MiniDumpWithUnloadedModules | MiniDumpWithAvxXStateContext;
        const auto threads = stream(ThreadListStream, sizeof(ULONG));
        ULONG total = 0;
        if (threads) memcpy(&total, threads, sizeof(total));
        bool stack = false;
        if (total && total <= 4096 &&
            stream(ThreadListStream, sizeof(ULONG) + total * sizeof(MINIDUMP_THREAD))) {
            for (ULONG i = 0; i < total; ++i) {
                MINIDUMP_THREAD t{};
                memcpy(&t, threads + sizeof(ULONG) + i*sizeof(t), sizeof(t));
                if (t.ThreadId == exc.ThreadId && t.Stack.Memory.DataSize &&
                    get(t.Stack.Memory.Rva, t.Stack.Memory.DataSize)) stack = true;
            }
        }
        if (bytes > 8u * 1024 * 1024) site.status = "too-large";
        else if ((header.Flags & ~supported) || stream(Memory64ListStream, 1))
            site.status = "unsupported";
        else if (!stack || !exc.ThreadContext.DataSize ||
                 !get(exc.ThreadContext.Rva, exc.ThreadContext.DataSize))
            site.status = "incomplete";
        else {
            site.dump.assign(reinterpret_cast<const char *>(base),
                             reinterpret_cast<const char *>(base + bytes));
            site.status = "attached";
        }
    }
    auto pc = exc.ExceptionRecord.ExceptionAddress;
    string reason = hexcode(exc.ExceptionRecord.ExceptionCode);
    ULONG count = 0;
    if (auto list = stream(ModuleListStream, sizeof(count))) {
        memcpy(&count, list, sizeof(count));
        if (count > 4096 || !stream(ModuleListStream, sizeof(count) + count * sizeof(MINIDUMP_MODULE)))
            return reason;
        for (ULONG i = 0; i < count; ++i) {
            MINIDUMP_MODULE mod{};
            memcpy(&mod, list + sizeof(count) + i * sizeof(mod), sizeof(mod));
            if (pc < mod.BaseOfImage || pc - mod.BaseOfImage >= mod.SizeOfImage) continue;
            ULONG len = 0;
            auto name = get(mod.ModuleNameRva, sizeof(len));
            if (!name) break;
            memcpy(&len, name, sizeof(len));
            if (len > 4096 || len % 2 || !get(mod.ModuleNameRva, sizeof(len)+len)) break;
            wstring full(len / 2, L'\0');
            memcpy(full.data(), name + sizeof(len), len);
            auto leaf = fs::path(full).filename().wstring();
            string module;
            if (!_wcsicmp(leaf.c_str(), L"dbghelp.dll")) module = "dbghelp.dll";
            if (!_wcsicmp(leaf.c_str(), L"dontstarve_steam_x64.exe") ||
                !_wcsicmp(leaf.c_str(), L"dontstarve_dedicated_server_nullrenderer_x64.exe"))
                module = "DST";
#ifdef SJ_TEST_FIXTURES
            if (leaf == L"SJReportFixture.exe") module = "SJReportFixture.exe";
#endif
            if (!module.empty()) {
                site.image = module;
                site.offset = static_cast<unsigned>(pc-mod.BaseOfImage);
                site.size = mod.SizeOfImage;
                reason += " " + module + "+" + hexcode(site.offset);
                // CodeView RSDS: signature, GUID and age. Never read the PDB path.
                auto cv = get(mod.CvRecord.Rva, 24);
                if (module != "DST" && mod.CvRecord.DataSize >= 24 && cv &&
                    memcmp(cv, "RSDS", 4) == 0) {
                    GUID guid{};
                    DWORD age = 0;
                    memcpy(&guid, cv + 4, sizeof(guid));
                    memcpy(&age, cv + 20, sizeof(age));
                    wchar_t id[40]{};
                    if (StringFromGUID2(guid, id, 40)) {
                        for (int j = 1; j <= 36; ++j) site.debug_id += static_cast<char>(id[j]);
                        char suffix[12];
                        snprintf(suffix, sizeof(suffix), "-%lx", age);
                        site.debug_id += suffix;
                    }
                }
            }
            break;
        }
    }
    return reason;
}

struct LogTail {
    long long offset = 0;
    string partial;

    void read(const fs::path &path, FILETIME start, Diagnostics &s)
    {
        Handle file{CreateFileW(path.c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
        if (file.h == INVALID_HANDLE_VALUE) return;
        FILETIME written{};
        LARGE_INTEGER size{}, pos{};
        if (!GetFileTime(file.h, nullptr, nullptr, &written) ||
            !GetFileSizeEx(file.h, &size) || CompareFileTime(&written, &start) < 0) return;
        if (size.QuadPart < offset) { offset = 0; partial.clear(); }
        if (size.QuadPart-offset > 2*1024*1024) {
            offset = size.QuadPart-2*1024*1024;
            partial.clear();
        }
        pos.QuadPart = offset;
        if (!SetFilePointerEx(file.h, pos, nullptr, FILE_BEGIN)) return;
        char buf[8192];
        DWORD n;
        while (offset < size.QuadPart && ReadFile(file.h, buf, sizeof(buf), &n, nullptr) && n) {
            offset += n;
            for (DWORD i=0; i<n; ++i) {
                if (buf[i] == '\n') {
                    s.parse(partial);
                    partial.clear();
                } else if (buf[i] != '\r' && partial.size() <= 1024) partial += buf[i];
            }
        }
    }
};

static bool unresponsive(DWORD pid)
{
    struct Search { DWORD pid; HWND hwnd; } query{pid, nullptr};
    EnumWindows([](HWND hwnd, LPARAM data) -> BOOL {
        auto &q = *reinterpret_cast<Search *>(data);
        DWORD owner = 0;
        GetWindowThreadProcessId(hwnd, &owner);
        if (owner != q.pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER)) return TRUE;
        q.hwnd = hwnd;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&query));
    if (!query.hwnd) return false;
    DWORD_PTR reply;
    return !SendMessageTimeoutW(query.hwnd, WM_NULL, 0, 0,
        SMTO_ABORTIFHUNG | SMTO_BLOCK, 500, &reply) && IsWindow(query.hwnd);
}

static int monitor(DWORD pid, const fs::path &log, bool client, bool jit, const fs::path &exe)
{
    if (!consent()) return 0;
    Handle parent{OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
    FILETIME started{}, end{}, kernel{}, user{};
    wchar_t image[32768];
    DWORD length = static_cast<DWORD>(size(image));
    if (!parent.h || !GetProcessTimes(parent.h, &started, &end, &kernel, &user) ||
        !QueryFullProcessImageNameW(parent.h, 0, image, &length)) return 2;
    auto expected = client ? L"dontstarve_steam_x64.exe" : L"dontstarve_dedicated_server_nullrenderer_x64.exe";
    bool fixture = false;
#ifdef SJ_TEST_FIXTURES
    fixture = fs::path(image).filename() == L"SJReportFixture.exe";
#endif
    if (!fixture && _wcsicmp(fs::path(image).filename().c_str(), expected)) return 2;
    if (log.filename() != (client ? L"client_log.txt" : L"server_log.txt")) return 2;
    // Prefer the intended destination in a distributed build. An unrelated
    // SENTRY_DSN inherited from the desktop must not redirect player reports.
    string dsn;
    ifstream(exe.parent_path() / "dsn.txt") >> dsn;
    if (dsn.empty() && getenv("STARVEJIT_REPORTS") && getenv("SENTRY_DSN"))
        dsn = getenv("SENTRY_DSN");
    if (dsn.empty()) return 3;
    const bool development = getenv("SENTRY_ENVIRONMENT") &&
        string_view(getenv("SENTRY_ENVIRONMENT")) == "development";
    if (dsn.find("https://") != 0 && !(development &&
        regex_match(dsn, regex(R"(http://[a-zA-Z0-9]+@127\.0\.0\.1:[0-9]+/[0-9]+)")))) return 3;
    const bool detailed = include_dumps();
    // Basic mode must never flush a detailed report left offline.
    auto cache = settings_dir() / (development ? "development" : "production");
    if (detailed) cache += "-minidumps";
    fs::create_directories(cache);
    if (!init_reporting(dsn, cache, development, detailed)) return 4;

    Diagnostics s;
    s.role = client ? "client" : "server";
    if (!client) {
        s.session = "dedicated";
        auto shard = log.parent_path().filename().wstring();
        if (!_wcsicmp(shard.c_str(), L"Master")) s.shard = "Master";
        if (!_wcsicmp(shard.c_str(), L"Caves")) s.shard = "Caves";
    }
    s.jit = jit ? "ON" : "OFF";
    LogTail tail;
    ULONGLONG begin = GetTickCount64(), hang_since = 0, lua_since = 0, terminal_since = 0;
    auto dump = log.parent_path() / (client ? L"donotstarvetogether_client.dmp" : L"donotstarvetogether_server.dmp");
    set<string> sent;
    auto allowed = [&] { return consent() && (!detailed || include_dumps()); };
    auto report = [&](const string &kind, const string &msg, const LuaFault *lua = nullptr) {
        // Leave room for a terminal crash even if the mod is spamming errors.
        if (lua && sent.size() >= 6) return;
        if (sent.size() < 8 && sent.insert(kind + ":" + msg).second && allowed())
            send_report(s, kind, msg, static_cast<unsigned>((GetTickCount64()-begin)/1000), lua);
    };
    auto flush_lua = [&] {
        s.finish_trace();
        for (const auto &fault : s.pending) report("LuaError", fault.reason(), &fault);
        s.pending.clear();
        lua_since = 0;
    };
    for (;;) {
        DWORD wait = WaitForSingleObject(parent.h, fixture ? 100 : 1000);
        if (wait == WAIT_FAILED || !allowed()) break;
        bool exited = wait == WAIT_OBJECT_0;
        tail.read(log, started, s);
        if (exited && !tail.partial.empty()) s.parse(tail.partial);
        auto now = GetTickCount64();

        PROCESS_MEMORY_COUNTERS memory{};
        if (GetProcessMemoryInfo(parent.h, &memory, sizeof(memory))) {
            if (memory.WorkingSetSize)
                s.working_mib = static_cast<unsigned>(memory.WorkingSetSize >> 20);
            s.peak_mib = max(s.peak_mib, static_cast<unsigned>(memory.PeakWorkingSetSize >> 20));
        }
        if (GetProcessTimes(parent.h, &started, &end, &kernel, &user)) {
            auto ticks = [](FILETIME t) { return (ULONGLONG(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
            s.cpu_seconds = static_cast<unsigned>((ticks(kernel) + ticks(user)) / 10000000);
        }
        if (exited || s.dump_written || !s.assertion.empty()) {
            // Klei can log the assertion before it has closed its dump file.
            // Collect subsequent evidence before choosing one primary event.
            if (!terminal_since) terminal_since = now;
            if (!exited && now - terminal_since < (fixture ? 1000 : 3000)) continue;
            s.finish_trace();
            DWORD code = 0;
            if (exited && GetExitCodeProcess(parent.h, &code) && code)
                s.exit_code = hexcode(code);
            s.native.reason = dump_site(dump, started, pid, s.native, detailed);
            if (s.dump_written && s.native.reason.empty()) s.native.status = "not-verified";
            if (!s.assertion.empty()) {
                auto reason = "Assertion at " + s.assertion;
                if (!s.last_asset.empty()) reason += " (" + s.last_asset + ")";
                report("DSTAssertion", reason);
            } else if (!s.native.reason.empty() || s.dump_written) {
                report("NativeCrash", s.native.reason.empty() ? "DST crash dump" : s.native.reason);
            } else if ((code & 0xc0000000) == 0xc0000000 && code != 0xc000013a) {
                report("NativeCrash", hexcode(code));
            } else if (!s.pending.empty()) {
                flush_lua();
            } else if (sent.empty() && !s.shutting_down && code != 0 && code != 0xc000013a) {
                report("UnexpectedExit", string(s.ready ? "In game " : "At startup ") + hexcode(code));
            }
            break;
        }
        if (s.has_lua()) {
            if (!lua_since) lua_since = now;
            if (now-lua_since >= (fixture ? 900 : 3000)) flush_lua();
        }
        if (client && now-begin > (fixture ? 100 : 90000) && unresponsive(pid)) {
            if (!hang_since) hang_since = now;
            s.hang_seconds = static_cast<unsigned>((now-hang_since)/1000);
            if (now-hang_since >= (fixture ? 800 : 60000)) report("GameHang", "Window stopped responding");
        } else hang_since = 0;
    }
    close_reporting();
    return 0;
}

int wmain(int argc, wchar_t **argv)
try {
    if (argc == 1) return configure();
    if (argc != 6 || wcscmp(argv[1], L"--watch")) return 2;
    return monitor(wcstoul(argv[2], nullptr, 10), argv[3], !wcscmp(argv[4], L"client"),
                   !wcscmp(argv[5], L"on"), fs::absolute(argv[0]));
} catch (const exception &) {
    // A reporting failure must never affect the game.
    return 5;
}
