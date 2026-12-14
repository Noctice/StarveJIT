// One diagnostic -> one Sentry event and its attachments, in one envelope.
#include "report.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string_view>

using namespace std;

namespace {
// Keep arbitrary UTF-8, including control characters in Lua strings. Replace
// malformed byte sequences so a bad log encoding cannot invalidate an event.
string quote_json(string_view s)
{
    string out = "\"";
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i++];
        if (c == '"' || c == '\\') {
            out += '\\'; out += char(c);
        } else if (c < 0x20) {
            char escaped[8];
            snprintf(escaped, sizeof(escaped), "\\u%04x", unsigned(c));
            out += escaped;
        } else if (c < 0x80) {
            out += char(c);
        } else {
            unsigned n = c < 0xc2 ? 0 : c <= 0xdf ? 1 : c <= 0xef ? 2 : c <= 0xf4 ? 3 : 0;
            bool valid = n && s.size()-i >= n;
            for (unsigned j = 0; valid && j < n; ++j) valid = (s[i+j] & 0xc0) == 0x80;
            if (valid) {
                unsigned char b = s[i];
                valid = !((c == 0xe0 && b < 0xa0) || (c == 0xed && b >= 0xa0) ||
                          (c == 0xf0 && b < 0x90) || (c == 0xf4 && b >= 0x90));
            }
            if (valid) {
                out.append(s.data()+i-1, n+1);
                i += n;
            } else out += "\\ufffd";
        }
    }
    return out + '"';
}

struct Json {
    string content;
    void add(const string &value) {
        if (!content.empty()) content += ',';
        content += value;
    }
    void raw(const string &key, const string &value) { add(quote_json(key) + ":" + value); }
    void str(const string &key, const string &value) {
        if (!value.empty()) raw(key, quote_json(value));
    }
    void boolean(const string &key, bool value) { raw(key, value ? "true" : "false"); }
    template <typename T> void num(const string &key, T value) { raw(key, to_string(value)); }
    void scaled(const string &key, uint64_t value, double divisor) {
        ostringstream format;
        format.imbue(locale::classic());
        format << fixed << setprecision(3) << (value / divisor);
        raw(key, format.str());
    }
    string object() const { return "{" + content + "}"; }
    string array() const { return "[" + content + "]"; }
};

string hexval(uint64_t n) {
    ostringstream out;
    out << "0x" << hex << n;
    return out.str();
}

string lua_frames(const LuaFault &fault)
{
    Json frames;
    for (auto it = fault.frames.rbegin(); it != fault.frames.rend(); ++it) {
        Json frame, vars;
        frame.str("filename", it->file);
        frame.str("function", it->function);
        frame.str("platform", "lua");
        if (it->line > 0) frame.num("lineno", it->line);
        if (!it->scope.empty()) {
            Json data;
            data.str("scope", it->scope);
            frame.raw("data", data.object());
        }
        // A Lua scope may shadow an earlier local with the same name.
        set<string> names;
        for (const auto &[name, value] : it->vars) {
            string key = name;
            for (unsigned index = 2; !names.insert(key).second; ++index)
                key = name + "#" + to_string(index);
            vars.raw(key, quote_json(value));
        }
        if (!vars.content.empty()) frame.raw("vars", vars.object());
        frames.add(frame.object());
    }
    return frames.array();
}

void native_stack(Json &event, Json &exception, const NativeSite &site)
{
    Json frames, images;
    for (auto it = site.frames.rbegin(); it != site.frames.rend(); ++it) {
        Json frame;
        frame.str("instruction_addr", hexval(it->addr));
        frame.str("package", it->module);
        frame.str("function", it->symbol);
        if (!it->region.empty()) {
            Json data;
            data.str("region", it->region);
            data.str("offset", hexval(it->offset));
            frame.raw("data", data.object());
        }
        frames.add(frame.object());
    }
    if (!frames.content.empty()) {
        Json stack;
        stack.raw("frames", frames.array());
        exception.raw("stacktrace", stack.object());
    }
    for (const auto &img : site.images) {
        Json image;
        image.str("type", img.type);
        image.str("code_file", img.code_file);
        image.str("debug_id", img.debug_id);
        image.str("code_id", img.code_id);
        image.str("image_addr", hexval(img.image_addr));
        image.str("arch", "x86_64");
        image.num("image_size", img.image_size);
        images.add(image.object());
    }
    if (!images.content.empty()) {
        Json meta;
        meta.raw("images", images.array());
        event.raw("debug_meta", meta.object());
    }
}

void context(Json &event, const Diagnostics &s, const string &kind, unsigned uptime)
{
    const auto &sys = s.sys;
    const auto &t = s.telemetry;
    bool client = s.role == "client";
    Json tags, contexts, os, device, dst, sj;
    tags.str("dst.build", s.build == "unknown" && !t.dst_build.empty() ? t.dst_build : s.build);
    tags.str("dst.role", s.role);
    tags.str("dst.platform", sys.platform_tag);
    tags.str("jit", s.jit);
    if (sys.platform_tag == "linux" && t.valid)
        tags.str("mjit", t.mjit_enabled ? (t.mjit_active ? "active" : "enabled") : "off");
    tags.str("companion", s.companion);
    tags.str("fault", kind);
    tags.str("phase", s.phase);
    tags.str("session", s.session);
    tags.str("shard", s.shard);
    tags.str("minidump", s.native.status.empty() ? "none" : s.native.status);
    tags.str("crash.region", s.native.region.empty() ? "unknown" : s.native.region);
    if (t.valid && t.crash_recorded && !t.crash_trace_loc.empty())
        tags.str("crash.trace", t.crash_trace_loc);
    tags.str("log_attached", s.log.empty() ? "false" : "true");
    if (!s.third_party_dlls.empty()) tags.str("third_party_dlls", s.third_party_dlls);
    if (kind == "DSTAssertion" && !s.assertion_site.empty() && s.assertion_site != "unknown")
        tags.str("assertion.site", s.assertion_site);
    event.raw("tags", tags.object());

    os.str("name", sys.os_name);
    os.str("version", sys.os_version);
    os.str(sys.platform_tag == "linux" ? "kernel_version" : "build", sys.os_build);
    os.str("wine_version", sys.wine_version);
    contexts.raw("os", os.object());
    device.str("arch", "x86_64");
    device.str("cpu_description", sys.cpu_model);
    device.num("processor_count", sys.logical_cpus);
    device.num("memory_size", sys.ram_bytes);
    device.num("free_memory", sys.avail_ram_bytes);
    contexts.raw("device", device.object());
    if (client) {
        Json gpu;
        gpu.str("name", s.gl_renderer.empty() ? sys.gpu_name : s.gl_renderer);
        gpu.str("driver_version", sys.gpu_driver);
        gpu.str("threaded_renderer", s.threaded_renderer);
        if (!gpu.content.empty()) contexts.raw("gpu", gpu.object());
    }
    dst.str("steam_build", s.steam_build);
    dst.num("uptime_sec", uptime);
    dst.num("working_set_mib", s.working_mib);
    dst.num("peak_working_set_mib", s.peak_mib);
    dst.num("cpu_seconds", s.cpu_seconds);
    if (kind == "GameHang") dst.num("unresponsive_seconds", s.hang_seconds);
    dst.str("exit_code", s.exit_code);
    dst.num("mod_count", s.mods.size());
    dst.str("last_missing_asset", s.last_asset);
    dst.str("third_party_dlls", s.third_party_dlls);
    if (kind == "DSTAssertion" && !s.native.dump.empty()) dst.str("assertion", s.assertion);
    contexts.raw("dst", dst.object());

    sj.str("engine_version", t.engine_version.empty() ? s.engine : t.engine_version);
    if (t.valid) {
        sj.num("jit_flags", t.jit_flags);
        sj.boolean("own_alloc", t.own_alloc);
        sj.boolean("auto_gc", t.auto_gc);
        sj.str("active_patches", t.active_patches);
        sj.scaled("gc_total_mib", t.gc_total_bytes, 1048576.);
        sj.num("traces_compiled", t.traces_compiled);
        sj.num("live_traces", t.live_traces);
        sj.num("traces_aborted", t.traces_aborted);
        sj.num("traces_flushed", t.traces_flushed);
        sj.scaled("mcode_used_kib", t.mcode_total_bytes - min(t.mcode_free_bytes,t.mcode_total_bytes), 1024.);
        sj.scaled("mcode_total_kib", t.mcode_total_bytes, 1024.);
        if (t.last_trace_no || !t.last_trace_loc.empty()) {
            Json last;
            last.num("number", t.last_trace_no);
            last.str("location", t.last_trace_loc);
            sj.raw("last_trace", last.object());
        }
        sj.num("last_abort_code", t.last_abort_code);
        sj.num("mjit_compiled_funcs", t.mjit_compiled_funcs);
        sj.num("mjit_failed_funcs", t.mjit_failed_funcs);
        sj.scaled("mjit_mcode_kib", t.mjit_mcode_bytes, 1024.);
        sj.num("mjit_arenas", t.mjit_arenas);
        sj.str("panic_msg", t.panic_msg);
        sj.str("crash_code_range", s.native.code_range);
        if (t.crash_recorded) {
            if (t.crash_fault_addr || t.crash_signal == 0xc0000005u || t.crash_signal == 0xc0000006u)
                sj.str("crash_fault_addr", hexval(t.crash_fault_addr));
            if (sys.platform_tag != "linux") {
                if (t.crash_si_code == 0) sj.str("crash_access_type", "read");
                else if (t.crash_si_code == 1) sj.str("crash_access_type", "write");
                else if (t.crash_si_code == 8) sj.str("crash_access_type", "exec");
            }
            if (t.crash_rip) sj.str("crash_rip", hexval(t.crash_rip));
            if (t.crash_has_regs) {
                static constexpr const char *kRegNames[SJ_TELEMETRY_NUM_REGS] = {
                    "rax", "rbx", "rcx", "rdx", "rsi", "rdi",
                    "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"
                };
                Json regs;
                for (size_t i = 0; i < SJ_TELEMETRY_NUM_REGS; ++i)
                    regs.str(kRegNames[i], hexval(t.crash_regs[i]));
                regs.str("rsp", hexval(t.crash_rsp));
                regs.str("rbp", hexval(t.crash_rbp));
                regs.str("rip", hexval(t.crash_rip));
                sj.raw("crash_regs", regs.object());
            }
            if (!t.crash_mcode.empty()) {
                string hex_bytes;
                hex_bytes.reserve(t.crash_mcode.size() * 3);
                for (size_t i = 0; i < t.crash_mcode.size(); ++i) {
                    if (i) hex_bytes += ' ';
                    char b[4];
                    snprintf(b, sizeof(b), "%02x", unsigned(t.crash_mcode[i]));
                    hex_bytes += b;
                }
                sj.str("crash_mcode", hex_bytes);
                sj.num("crash_mcode_offset", t.crash_mcode_off);
            }
            if (t.crash_trace_no || !t.crash_trace_loc.empty()) {
                Json ct;
                if (t.crash_trace_no) ct.num("number", t.crash_trace_no);
                ct.str("location", t.crash_trace_loc);
                sj.raw("crash_trace", ct.object());
            }
        }
    }
    if (!sj.content.empty()) contexts.raw("starvejit", sj.object());
    event.raw("contexts", contexts.object());
}

void item(string &wire, const string &file, string_view bytes, const string &type = "event.attachment")
{
    Json meta;
    meta.str("type", file.empty() ? "event" : "attachment");
    meta.num("length", bytes.size());
    if (!file.empty()) {
        meta.str("filename", file);
        meta.str("attachment_type", type);
        meta.str("content_type", type == "event.minidump" ? "application/octet-stream" : "text/plain");
    }
    wire += meta.object() + "\n";
    wire.append(bytes.data(), bytes.size());
    wire += '\n';
}
} // namespace

string envelope(const Diagnostics &s, const string &kind, const string &reason,
                const string &key, unsigned uptime, const LuaFault *lua,
                const string &id, const string &environment, const string &dsn)
{
    Json header, event, extra, mods, fingerprint;
    header.str("event_id", id);
    header.str("dsn", dsn);
    event.str("event_id", id);
    event.num("timestamp", chrono::duration_cast<chrono::seconds>(chrono::system_clock::now().time_since_epoch()).count());
    event.str("platform", lua ? "other" : "native");
    event.str("level", lua || kind == "GameHang" ? "error" : "fatal");
    event.str("environment", environment);
    event.str("release", "starvejit@" SJ_RELEASE);
    context(event, s, kind, uptime);

    for (const auto &[mod_id, mod] : s.mods)
        mods.str(mod_id, mod.name.empty() || mod.name == mod_id ? mod.version : mod.name + " @ " + mod.version);
    extra.raw("mods", mods.object());
    if (lua && lua->occurrences > 1) extra.num("traceback_count", lua->occurrences);
    if (!lua && kind != "GameHang") {
        Json traces;
        for (const auto &fault : s.pending) {
            if (s.sent_lua_keys.count(fault.fingerprint_key())) continue;
            Json trace;
            trace.str("error", fault.reason());
            if (!fault.frames.empty()) trace.raw("frames", lua_frames(fault));
            if (fault.occurrences > 1) trace.num("count", fault.occurrences);
            traces.add(trace.object());
        }
        if (!traces.content.empty()) extra.raw("related_lua", traces.array());
    }
    event.raw("extra", extra.object());
    if (s.native.dump.empty()) {
        Json exception, values, wrapper;
        exception.str("type", kind);
        exception.str("value", reason);
        if (lua && !lua->frames.empty()) {
            Json stack;
            stack.raw("frames", lua_frames(*lua));
            exception.raw("stacktrace", stack.object());
        } else if (!lua) native_stack(event, exception, s.native);
        values.add(exception.object());
        wrapper.raw("values", values.array());
        event.raw("exception", wrapper.object());
    } else {
        if (kind == "DSTAssertion") {
            string title = (!s.assertion_site.empty() && s.assertion_site != "unknown")
                ? "DSTAssertion: " + s.assertion_site : "DST assertion";
            event.str("message", title);
        } else {
            event.str("message", reason);
        }
    }
    fingerprint.add(quote_json(kind));
    fingerprint.add(quote_json(key));
    event.raw("fingerprint", fingerprint.array());

    string wire = header.object() + "\n";
    item(wire, "", event.object());
    if (!s.log.empty()) item(wire, s.role + "_log.txt", s.log.render());
    if (!s.starvejit_log.empty()) item(wire, "starvejit.log", s.starvejit_log);
    if (!s.native.dump.empty())
        item(wire, "dst.dmp", {s.native.dump.data(), s.native.dump.size()}, "event.minidump");
    if (!s.native.extra_attachment_text.empty())
        item(wire, s.native.extra_attachment_name, s.native.extra_attachment_text);
    return wire;
}
