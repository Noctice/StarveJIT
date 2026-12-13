#include "report.hpp"
#include <windows.h>
#include <sentry.h>
#include <cstdio>
#include <algorithm>
#include <sstream>

using namespace std;

static sentry_value_t text(const string &str)
{
    return sentry_value_new_string_n(str.c_str(), str.size());
}

static void put(sentry_value_t obj, const char *key, const string &str)
{
    sentry_value_set_by_key(obj, key, text(str));
}

static string utf8(const wchar_t *s)
{
    if (!*s) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    string out(n, 0);
    if (n) WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n, nullptr, nullptr);
    if (!out.empty()) out.pop_back();
    return out;
}

static sentry_value_t system_specs()
{
    auto specs = sentry_value_new_object();
    wchar_t model[160]{};
    DWORD bytes = sizeof(model);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, model, &bytes) == ERROR_SUCCESS)
        put(specs, "cpu", utf8(model));
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        sentry_value_set_by_key(specs, "ram_mib", sentry_value_new_int64(mem.ullTotalPhys >> 20));
        sentry_value_set_by_key(specs, "available_mib", sentry_value_new_int64(mem.ullAvailPhys >> 20));
    }
    sentry_value_set_by_key(specs, "logical_cpus",
        sentry_value_new_int32(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)));
    DISPLAY_DEVICEW display{};
    display.cb = sizeof(display);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &display, 0); ++i) {
        if (display.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) {
            put(specs, "display_adapter", utf8(display.DeviceString));
            constexpr wchar_t prefix[] = L"\\Registry\\Machine\\";
            if (!_wcsnicmp(display.DeviceKey, prefix, size(prefix)-1)) {
                wchar_t version[64]{};
                DWORD len = sizeof(version);
                if (RegGetValueW(HKEY_LOCAL_MACHINE, display.DeviceKey + size(prefix)-1,
                                 L"DriverVersion", RRF_RT_REG_SZ, nullptr, version, &len) == ERROR_SUCCESS
                    && wcsspn(version, L"0123456789.") == wcslen(version)) {
                    put(specs, "display_driver", utf8(version));
                }
            }
            break;
        }
    }
    return specs;
}

// The reporter's own modules, paths and threads are unrelated to DST.
static sentry_value_t clean(sentry_value_t event, void *)
{
    for (auto key : {"user", "server_name", "debug_meta", "threads", "modules", "request"})
        sentry_value_remove_by_key(event, key);
    auto contexts = sentry_value_get_by_key(event, "contexts");
    for (auto key : {"app", "device"})
        sentry_value_remove_by_key(contexts, key);
    // The SDK adds the reporter's own image list during capture. Replace it
    // with just the image containing DST's fault, if we know its debug ID.
    auto extra = sentry_value_get_by_key(event, "extra");
    auto meta = sentry_value_get_by_key(extra, "fault_image");
    if (!sentry_value_is_null(meta)) {
        sentry_value_set_by_key(event, "debug_meta", sentry_value_incref(meta));
        sentry_value_remove_by_key(extra, "fault_image");
    }
    return event;
}

bool init_reporting(const string &dsn, const fs::path &cache, bool development, bool detailed)
{
    auto opts = sentry_options_new();
    if (!opts) return false;
    sentry_options_set_dsn(opts, dsn.c_str());
    sentry_options_set_database_pathw(opts, cache.c_str());
    sentry_options_set_release(opts, "starvejit@" SJ_RELEASE);
    sentry_options_set_environment(opts, development ? "development" : "production");
    sentry_options_set_symbolize_stacktraces(opts, 0);
    sentry_options_set_auto_session_tracking(opts, 0);
    sentry_options_set_attach_stacktrace(opts, 0);
    sentry_options_set_before_send(opts, [](sentry_value_t event, sentry_hint_t *, void *) {
        return clean(event, nullptr);
    }, nullptr);
    sentry_options_set_before_transaction(opts, clean, nullptr);
    sentry_options_set_http_retry(opts, 1);
    sentry_options_set_cache_max_items(opts, 20);
    sentry_options_set_cache_max_size(opts, (detailed ? 32 : 2) * 1024 * 1024);
    sentry_options_set_cache_max_age(opts, 7 * 86400);
    sentry_options_set_traces_sample_rate(opts, development ? 1.0 : .1);
    return sentry_init(opts) == 0;
}

void send_report(const Diagnostics &s, const string &kind, const string &reason, unsigned uptime, const LuaFault *lua)
{
    auto ctx = sentry_transaction_context_new("Process DST diagnostic", "crash.report");
    auto tx = sentry_transaction_start(ctx, sentry_value_new_null());
    if (tx) sentry_set_transaction_object(tx);
    auto event = sentry_value_new_event();
    put(event, "level", kind == "LuaError" || kind == "GameHang" ? "error" : "fatal");
    auto tags = sentry_value_new_object();
    put(tags, "dst.build", s.build);
    put(tags, "dst.role", s.role);
    put(tags, "jit", s.jit);
    put(tags, "companion", s.companion);
    put(tags, "fault", kind);
    put(tags, "phase", s.phase);
    if (!s.session.empty()) put(tags, "session", s.session);
    if (!s.shard.empty()) put(tags, "shard", s.shard);
    if (!s.threaded_renderer.empty()) put(tags, "threaded_renderer", s.threaded_renderer);
    if (!s.steam_build.empty()) put(tags, "steam.build", s.steam_build);
    if (!s.engine.empty() && s.engine != SJ_RELEASE) put(tags, "engine", s.engine);
    if (!s.native.status.empty()) put(tags, "minidump", s.native.status);
    sentry_value_set_by_key(event, "tags", tags);
    auto extra = sentry_value_new_object();
    sentry_value_set_by_key(extra, "hardware", system_specs());
    sentry_value_set_by_key(extra, "uptime_sec", sentry_value_new_int64(uptime));
    if (s.working_mib) sentry_value_set_by_key(extra, "working_set_mib", sentry_value_new_int64(s.working_mib));
    if (s.peak_mib) sentry_value_set_by_key(extra, "peak_working_set_mib", sentry_value_new_int64(s.peak_mib));
    if (s.cpu_seconds) sentry_value_set_by_key(extra, "cpu_seconds", sentry_value_new_int64(s.cpu_seconds));
    if (s.hang_seconds) sentry_value_set_by_key(extra, "unresponsive_seconds", sentry_value_new_int64(s.hang_seconds));
    if (!s.renderer.empty()) put(extra, "renderer", s.renderer);
    if (!s.exit_code.empty()) put(extra, "exit_code", s.exit_code);
    if (!s.native.reason.empty() && kind != "NativeCrash") put(extra, "native_fault", s.native.reason);
    auto mods = sentry_value_new_object();
    for (const auto &[id, mod] : s.mods) {
        auto info = sentry_value_new_object();
        put(info, "version", mod.version);
        if (!mod.name.empty()) put(info, "name", mod.name);
        sentry_value_set_by_key(mods, id.c_str(), info);
    }
    sentry_value_set_by_key(extra, "mods", mods);
    if (lua && lua->occurrences > 1)
        sentry_value_set_by_key(extra, "traceback_count", sentry_value_new_int64(lua->occurrences));
    if (!lua && !s.pending.empty()) {
        auto traces = sentry_value_new_list();
        for (const auto &fault : s.pending) {
            auto trace = sentry_value_new_object();
            put(trace, "error", fault.reason());
            auto stack = sentry_value_new_list();
            for (const auto &f : fault.frames) sentry_value_append(stack, text(f.location()));
            sentry_value_set_by_key(trace, "frames", stack);
            sentry_value_set_by_key(trace, "count", sentry_value_new_int64(fault.occurrences));
            sentry_value_append(traces, trace);
        }
        sentry_value_set_by_key(extra, "related_lua", traces);
    }
    auto exception = sentry_value_new_exception(kind.c_str(), reason.c_str());
    ostringstream excerpt;
    for (const auto &entry : s.history) {
        excerpt << entry.time << "  " << entry.message;
        if (entry.count > 1) excerpt << " (x" << entry.count << ")";
        excerpt << '\n';
    }
    if (s.native.dump.empty() && !s.native.debug_id.empty()) {
        // Rebase to a constant address. Only the relative offset is relevant.
        auto meta = sentry_value_new_object();
        auto images = sentry_value_new_list();
        auto image = sentry_value_new_object();
        put(image, "type", "pe");
        put(image, "code_file", s.native.image);
        put(image, "debug_id", s.native.debug_id);
        put(image, "image_addr", "0x10000000");
        put(image, "arch", "x86_64");
        sentry_value_set_by_key(image, "image_size", sentry_value_new_int64(s.native.size));
        sentry_value_append(images, image);
        sentry_value_set_by_key(meta, "images", images);
        sentry_value_set_by_key(extra, "fault_image", meta);
        auto stack = sentry_value_new_object();
        auto frames = sentry_value_new_list();
        auto frame = sentry_value_new_object();
        char addr[32];
        snprintf(addr, sizeof(addr), "0x%llx", 0x10000000ULL+s.native.offset);
        put(frame, "instruction_addr", addr);
        put(frame, "package", s.native.image);
        sentry_value_append(frames, frame);
        sentry_value_set_by_key(stack, "frames", frames);
        sentry_value_set_by_key(exception, "stacktrace", stack);
    } else if (lua && !lua->frames.empty()) {
        auto stack = sentry_value_new_object();
        auto frames = sentry_value_new_list();
        for (auto it = lua->frames.rbegin(); it != lua->frames.rend(); ++it) {
            auto frame = sentry_value_new_object();
            put(frame, "filename", it->file);
            if (!it->function.empty()) put(frame, "function", it->function);
            put(frame, "platform", "lua");
            sentry_value_set_by_key(frame, "lineno", sentry_value_new_int32(it->line));
            sentry_value_append(frames, frame);
        }
        sentry_value_set_by_key(stack, "frames", frames);
        sentry_value_set_by_key(exception, "stacktrace", stack);
    }
    sentry_value_set_by_key(event, "extra", extra);
    // Sentry reconstructs the native exception and threads from event.minidump.
    // Sending a second synthetic native stack would duplicate the same crash.
    if (s.native.dump.empty()) {
        sentry_event_add_exception(event, exception);
    } else {
        sentry_value_decref(exception);
        put(event, "message", reason);
    }
    auto fingerprint = sentry_value_new_list();
    sentry_value_append(fingerprint, text(kind));
    // The status code alone would group unrelated faults outside known
    // images. Let Sentry use the actual native stack in that case.
    sentry_value_append(fingerprint, text(kind == "NativeCrash" && !s.native.dump.empty()
        && s.native.image.empty() ? "{{ default }}" : reason));
    sentry_value_set_by_key(event, "fingerprint", fingerprint);
    const string timeline = excerpt.str();
    vector<sentry_uuid_t> attachments;
    if (!timeline.empty()) {
        attachments.push_back(sentry_add_attachment(sentry_attachment_from_bytes(
            timeline.data(), timeline.size(), "starvejit-timeline.txt")));
    }
    if (!s.native.dump.empty()) {
        auto attachment = sentry_attachment_from_bytes(s.native.dump.data(),
            s.native.dump.size(), "dst.dmp");
        sentry_attachment_set_type(attachment, SENTRY_ATTACHMENT_TYPE_MINIDUMP);
        attachments.push_back(sentry_add_attachment(attachment));
    }
    sentry_log_info("DST diagnostics: %s, %d mods, %d pending Lua errors",
        kind.c_str(), static_cast<int>(s.mods.size()), static_cast<int>(s.pending.size()));
    auto id = sentry_capture_event(event);
    for (const auto &a : attachments) sentry_remove_attachment(a);
    if (tx) sentry_transaction_finish(tx);
    char uuid[37]{};
    sentry_uuid_as_string(&id, uuid);
    printf("StarveJIT reporter: %s %s\n", kind.c_str(), uuid);
    fflush(stdout);
}

void close_reporting()
{
    sentry_close();
}
