#include "report.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <string_view>
#include <cstdio>
#include <regex>
#include <sstream>

using namespace std;

static string trim(string s)
{
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

// Keep the source, message and locals untouched. Only the grouping key
// removes run-specific values. A long Lua string must not exhaust the regex stack.
string normalize_for_fingerprint(const string &text)
{
    auto word = [](unsigned char c) { return isalnum(c) || c == '_'; };
    string out;
    for (size_t i = 0; i < text.size();) {
        if (text[i] == '0' && i+2 < text.size() && (text[i+1] == 'x' || text[i+1] == 'X') &&
            isxdigit(static_cast<unsigned char>(text[i+2]))) {
            i += 2;
            while (i < text.size() && isxdigit(static_cast<unsigned char>(text[i]))) ++i;
            out += "0x*";
        } else if (text[i] >= '0' && text[i] <= '9') {
            size_t start = i++;
            while (i < text.size() && text[i] >= '0' && text[i] <= '9') ++i;
            if (i-start >= 5 && (!start || !word(text[start-1])) && (i == text.size() || !word(text[i]))
                && !(start >= 9 && text.compare(start-9,9,"workshop-") == 0)) out += "<id>";
            else out.append(text,start,i-start);
        } else out += text[i++];
    }
    return out;
}

bool TelemetrySnapshot::classify_code_addr(uint64_t addr, string &region,
                                           string &label, string &range_desc,
                                           uint64_t &rel_off) const
{
    if ((!valid && !crash_recorded) || !addr) return false;
    for (const auto &r : ranges) {
        if (addr >= r.base && addr - r.base < r.size) {
            rel_off = addr - r.base;
            char buf[96];
            snprintf(buf, sizeof(buf), "0x%llx+0x%llx (size=0x%llx)",
                     static_cast<unsigned long long>(r.base),
                     static_cast<unsigned long long>(rel_off),
                     static_cast<unsigned long long>(r.size));
            range_desc = buf;
            switch (r.kind) {
            case SJ_RANGE_TRACE_MCODE:
                region = "jit_trace_mcode";
                label = "JIT:trace_mcode";
                return true;
            case SJ_RANGE_MJIT_ARENA:
                region = "jit_mjit";
                label = "JIT:mjit";
                return true;
            case SJ_RANGE_ESTUB:
                region = "jit_estub";
                label = "JIT:estub";
                return true;
            case SJ_RANGE_TRAMPOLINE:
                region = "trampoline";
                label = "StarveJIT:trampoline";
                return true;
            default:
                return false;
            }
        }
    }
    if (crash_recorded && addr == crash_rip && (crash_trace_no || !crash_trace_loc.empty())) {
        region = "jit_trace_mcode";
        label = "JIT:trace_mcode";
        rel_off = 0;
        range_desc = crash_trace_no ? ("trace#" + to_string(crash_trace_no)) : "JIT:trace_mcode";
        return true;
    }
    return false;
}

string LuaFault::reason() const
{
    return message.empty() ? "Lua runtime error" : message;
}

string LuaFault::fingerprint_key() const
{
    string key = normalize_for_fingerprint(message.empty() ? "Lua runtime error" : message);
    auto first = find_if(frames.begin(), frames.end(), [](const Frame &f) {
        return f.file != "[C]" && f.file != "(tail call)";
    });
    if (first != frames.end()) {
        key += " @ " + first->location();
        // If the crash site is in vanilla scripts/, include the first mod caller so
        // different mods triggering the same vanilla helper stay distinct.
        if (first->file.find("scripts/") == 0) {
            for (const auto &f : frames) {
                if (f.file.find("scripts/") != 0 && f.file != "[C]" && f.file != "(tail call)") {
                    key += " via " + f.location();
                    break;
                }
            }
        }
    }
    return key;
}

string FoldedLog::format_entry(const FoldedLine &e)
{
    string out;
    if (!e.first_stamp.empty()) {
        out += "[";
        out += e.first_stamp;
        out += "]: ";
    }
    out += e.body;
    if (e.count > 1) {
        out += "  [x" + to_string(e.count);
        if (!e.last_stamp.empty() && e.last_stamp != e.first_stamp)
            out += ", last " + e.last_stamp;
        out += "]";
    }
    return out;
}

void FoldedLog::append_entry(deque<FoldedLine> &buf, size_t &bytes,
                             const string &stamp, const string &body,
                             bool bounded)
{
    // Collapse immediate consecutive repeats.
    if (!buf.empty() && buf.back().body == body) {
        ++buf.back().count;
        if (!stamp.empty()) buf.back().last_stamp = stamp;
        return;
    }

    // Collapse repeating 2-line or 3-line cycles (common in DST per-tick mod spam).
    // If buf ends with [A, B, A] and incoming is B -> fold into [A, B] incrementing their counts.
    for (size_t period : {size_t(2), size_t(3)}) {
        if (buf.size() >= period * 2 - 1) {
            bool match = true;
            // Candidate second repetition spans indices [n - period + 1 .. n - 1] + incoming `body`.
            const size_t n = buf.size();
            const size_t base1 = n - (period * 2 - 1);
            const size_t base2 = n - (period - 1);
            for (size_t k = 0; k + 1 < period; ++k) {
                if (buf[base1 + k].body != buf[base2 + k].body) {
                    match = false;
                    break;
                }
            }
            if (match && buf[base1 + period - 1].body == body) {
                // Fold the partial second repetition back into the first repetition.
                for (size_t k = 0; k < period; ++k) {
                    unsigned add = (k + 1 < period) ? buf[base2 + k].count : 1u;
                    buf[base1 + k].count += add;
                    if (k + 1 < period && !buf[base2 + k].last_stamp.empty())
                        buf[base1 + k].last_stamp = buf[base2 + k].last_stamp;
                    else if (k + 1 == period && !stamp.empty())
                        buf[base1 + k].last_stamp = stamp;
                }
                for (size_t k = 0; k + 1 < period; ++k) {
                    bytes -= buf.back().body.size() + 32;
                    buf.pop_back();
                }
                return;
            }
        }
    }

    FoldedLine e{stamp, stamp, body, 1};
    bytes += body.size() + 32;
    buf.push_back(move(e));

    if (bounded) {
        while ((bytes > kMaxTailBytes || buf.size() > kMaxTailLines) && buf.size() > 1) {
            bytes -= buf.front().body.size() + 32;
            omitted_lines_ += buf.front().count;
            buf.pop_front();
        }
    }
}

void FoldedLog::push(const string &stamp, const string &raw_body)
{
    string body = raw_body;
    if (body.size() > kMaxTailBytes-64) body.resize(kMaxTailBytes-64);
    if (!split_) {
        append_entry(startup_, startup_bytes_, stamp, body, false);
        // A three-line cycle can still merge with the last five entries.
        // Keep that lookahead so line 80 does not split a spam burst.
        if (startup_.size() >= kStartupCap+5) {
            while (startup_.size()>kStartupCap) {
                size_t bytes=startup_.back().body.size()+32;
                startup_bytes_-=bytes;
                tail_bytes_+=bytes;
                tail_.push_front(move(startup_.back()));
                startup_.pop_back();
            }
            split_ = true;
        }
    } else {
        append_entry(tail_, tail_bytes_, stamp, body, true);
    }
}

void FoldedLog::reset()
{
    startup_.clear();
    tail_.clear();
    startup_bytes_ = 0;
    tail_bytes_ = 0;
    omitted_lines_ = 0;
    split_ = false;
}

string FoldedLog::render(size_t limit) const
{
    string header, recent;
    size_t n=0;
    for (const auto &entry : startup_)
        (n++ < kStartupCap ? header : recent) += format_entry(entry) + "\n";
    for (const auto &entry : tail_) recent += format_entry(entry) + "\n";
    if (recent.size()>kMaxTailBytes) recent.erase(0,recent.size()-kMaxTailBytes);
    if (omitted_lines_) header += "\n--- [ " + to_string(omitted_lines_) +
        " intermediate log lines omitted ] ---\n\n";
    string text = header + recent;
    if (limit && text.size()>limit) {
        size_t start = text.size()-limit;
        if (start > 0 && text[start - 1] == '\n') {
            text.erase(0, start);
        } else {
            auto nl = text.find('\n', start);
            text.erase(0, nl == string::npos || nl+1==text.size() ? start : nl+1);
        }
    }
    return text;
}

static bool ends_with_lua(const string &file)
{
    if (file.size() < 4) return false;
    const size_t n = file.size();
    return file[n - 4] == '.' &&
           tolower(static_cast<unsigned char>(file[n - 3])) == 'l' &&
           tolower(static_cast<unsigned char>(file[n - 2])) == 'u' &&
           tolower(static_cast<unsigned char>(file[n - 1])) == 'a';
}

static bool is_inline_console_snippet(const Frame &f, bool from_string)
{
    if (!from_string || f.line != 1) return false;
    if (ends_with_lua(f.file)) return false;
    if (f.file.find_first_of("/\\") != string::npos) return false;
    return true;
}

static bool is_remote_execute_line(const string &tbody)
{
    static constexpr char kMarker[] = "] ReceiveRemoteExecute(";
    static constexpr size_t kMarkerLen = sizeof(kMarker) - 1;
    if (tbody.rfind("Remote execute:", 0) == 0) return true;
    if (!tbody.empty() && tbody[0] == '[') {
        size_t rb = tbody.find(']');
        if (rb != string::npos &&
            tbody.compare(rb, kMarkerLen, kMarker) == 0)
            return true;
    }
    return false;
}

void Diagnostics::finish_trace()
{
    bool suppress_console_error = false;
    if (!collecting && header_pending && !header_wrapped && !current.frames.empty()) {
        // DST's ExecuteConsoleCommand() runs pcall(fn) and calls nolineprint(r)
        // with no "LUA ERROR stack traceback:" block. Never suppress any error
        // that has a traceback (collecting == true) or a crash-logger wrapper.
        if (!last_remote_exec_stamp.empty() &&
            !header_stamp.empty() &&
            header_stamp == last_remote_exec_stamp) {
            suppress_console_error = true;
            last_remote_exec_stamp.clear();
        } else if (current.frames.size() == 1 &&
                   is_inline_console_snippet(current.frames[0], header_from_string)) {
            suppress_console_error = true;
        }
    }
    if (!suppress_console_error && (collecting || (header_pending && !current.frames.empty()))) {
        if (!current.frames.empty() || !current.message.empty()) {
            const auto key = current.fingerprint_key();
            if (sent_lua_keys.count(key)) {
                current = {};
                collecting = first_frame_seen = speculative_message = in_panic_var = header_pending = false;
                header_stamp.clear();
                header_from_string = false;
                header_wrapped = false;
                return;
            }
            const string norm_msg = normalize_for_fingerprint(current.reason());
            const string top_loc = current.frames.empty() ? "" : current.frames.front().location();
            auto found = find_if(pending.begin(), pending.end(), [&](const LuaFault &other) {
                if (other.fingerprint_key() == key) return true;
                // Merge a truncated/header-only copy (<=1 frame) with a full-stack copy
                // of the exact same error message + top frame location in the same batch.
                if ((other.frames.size() <= 1 || current.frames.size() <= 1) &&
                    !top_loc.empty() && !other.frames.empty() &&
                    other.frames.front().location() == top_loc &&
                    normalize_for_fingerprint(other.reason()) == norm_msg)
                    return true;
                return false;
            });
            if (found != pending.end()) {
                ++found->occurrences;
                if (current.frames.size() > found->frames.size())
                    found->frames = move(current.frames);
                if (found->message.empty() && !current.message.empty())
                    found->message = move(current.message);
            } else if (pending.size() < 12) {
                pending.push_back(move(current));
            }
        }
    }
    current = {};
    collecting = false;
    first_frame_seen = false;
    speculative_message = false;
    in_panic_var = false;
    header_pending = false;
    header_stamp.clear();
    header_from_string = false;
    header_wrapped = false;
}

// Recognize quoted chunks and paths with spaces, drive letters or UTF-8.
// Supports both file.lua:line and DST ModSafeStartup file.lua(line,col) syntax.
// Leave the message/function text outside the location parser.
static bool location(string_view &text, Frame &frame, bool traceback,
                     bool *from_string = nullptr)
{
    if (from_string) *from_string = false;
    auto start = text.find_first_not_of(" \t");
    if (start == string_view::npos) return false;
    text.remove_prefix(start);
    bool paren_loc = false;
    if (text.substr(0,9) == "[string \"") {
        auto end = text.find("\"]:",9);
        if (end == string_view::npos) return false;
        frame.file = text.substr(9,end-9);
        text.remove_prefix(end+2);
        if (from_string) *from_string = true;
    } else if (traceback && (text.substr(0,4) == "=[C]" || text.substr(0,12) == "=(tail call)")) {
        size_t len = text[1] == '[' ? 4 : 12;
        frame.file = text.substr(1,len-1);
        text.remove_prefix(len);
        if (text.substr(0,4) == " in ") return true;
    } else if (traceback && text.substr(0,4) == "[C]:") {
        frame.file = "[C]";
        text.remove_prefix(3);
        return true;
    } else if (traceback && text.substr(0,12) == "(tail call):") {
        frame.file = "(tail call)";
        text.remove_prefix(11);
        return true;
    } else {
        auto end = text.find(".lua:");
        if (end != string_view::npos) end += 4;
        else if (traceback) {
            auto pend = text.find(".lua(");
            if (pend != string_view::npos) {
                end = pend + 4;
                paren_loc = true;
            } else {
                end = text.find(':');
            }
        }
        if (end == string_view::npos || !end) return false;
        auto file = text.substr(0,end);
        // A log line mentioning an error elsewhere isn't an error header.
        if (!traceback && file.find(": ") != string_view::npos) return false;
        frame.file = file;
        text.remove_prefix(end);
    }
    if (paren_loc) {
        if (text.empty() || text.front() != '(') return false;
        text.remove_prefix(1);
        auto parsed = from_chars(text.data(), text.data()+text.size(), frame.line);
        if (parsed.ec != errc()) return false;
        text.remove_prefix(size_t(parsed.ptr - text.data()));
        if (!text.empty() && text.front() == ',') {
            text.remove_prefix(1);
            int col = 0;
            auto cp = from_chars(text.data(), text.data()+text.size(), col);
            if (cp.ec != errc()) return false;
            text.remove_prefix(size_t(cp.ptr - text.data()));
        }
        if (text.empty() || text.front() != ')') return false;
        text.remove_prefix(1);
        return true;
    }
    if (text.empty() || text.front() != ':') return false;
    text.remove_prefix(1);
    auto parsed = from_chars(text.data(), text.data()+text.size(), frame.line);
    if (parsed.ec != errc()) return false;
    text.remove_prefix(size_t(parsed.ptr - text.data()));
    return true;
}

static bool parse_lua_error_header(string_view body, Frame &frame, string &msg,
                                   bool *from_string = nullptr,
                                   bool *wrapped_error = nullptr)
{
    if (from_string) *from_string = false;
    if (wrapped_error) *wrapped_error = false;
    bool wrapped = false;
    if (body.substr(0, 6) == "ERROR\t") {
        body.remove_prefix(6);
        wrapped = true;
    }
    // Strip mod crash-logger wrappers such as:
    //   "[workshop-2189004162 (Insight)]:\t\tText:\t[string \"...\"]:364: ..."
    if (!body.empty() && body.front() == '[') {
        auto close = body.find("]:");
        if (close != string_view::npos) {
            string_view rest = body.substr(close + 2);
            auto p = rest.find_first_not_of(" \t");
            if (p != string_view::npos && rest.substr(p, 5) == "Text:") {
                rest.remove_prefix(p + 5);
                auto q = rest.find_first_not_of(" \t");
                if (q != string_view::npos) {
                    body = rest.substr(q);
                    wrapped = true;
                }
            }
        }
    }
    const bool indented = !body.empty() && (body.front() == ' ' || body.front() == '\t');
    if (!location(body, frame, false, from_string) || body.empty() || body.front() != ':') return false;
    body.remove_prefix(1);
    if (!body.empty() && body.front() == ' ') body.remove_prefix(1);
    while (!body.empty() && (body.back() == ' ' || body.back() == '\t' || body.back() == '\r'))
        body.remove_suffix(1);
    auto desc = body;
    while (!desc.empty() && (desc.front() == ' ' || desc.front() == '\t')) desc.remove_prefix(1);
    if ((indented && desc.substr(0, 3) == "in ") ||
        desc.substr(0, 12) == "in function " ||
        desc == "in main chunk" ||
        desc == "in ?" ||
        desc.substr(0, 4) == "in (")
        return false;
    msg = body;
    if (msg.empty()) return false;
    if (wrapped_error) *wrapped_error = wrapped;
    return true;
}

static bool parse_traceback_frame(string_view body, Frame &frame)
{
    if (!location(body,frame,true)) return false;
    if (body.empty()) return true;
    if (body.front() == ':') body.remove_prefix(1);
    string desc = trim(string(body));
    if (desc.empty()) return true;
    if (desc == "?" && (frame.file == "(tail call)" || frame.file == "[C]")) {
        if (frame.file == "(tail call)") {
            frame.scope = "tail call";
            frame.function = "(tail call)";
        }
        return true;
    }
    if (desc.compare(0,3,"in ")) return false;
    desc = trim(desc.substr(3));
    if (!desc.empty() && desc.front() == '(') {
        auto end = desc.find(')');
        if (end == string::npos) return false;
        frame.scope = desc.substr(1,end-1);
        desc = trim(desc.substr(end+1));
    } else if (desc.compare(0, 9, "function ") == 0) {
        frame.scope = "function";
        desc = trim(desc.substr(9));
        if (desc.size() >= 2 && desc.front() == '\'' && desc.back() == '\'')
            desc = desc.substr(1, desc.size() - 2);
    } else if (desc == "main chunk") {
        frame.scope = "main";
        frame.function = "main chunk";
        return true;
    }
    auto range = desc.rfind(" <");
    if (range != string::npos && desc.back() == '>' &&
        desc.find_first_not_of("0123456789->",range+2) == string::npos) desc.resize(range);
    for (string suffix : {" (Lua)"," (C)"," (main)"," (tail call)"," (tail)"}) {
        if (desc.size() >= suffix.size() && desc.compare(desc.size()-suffix.size(),suffix.size(),suffix) == 0) {
            desc.resize(desc.size()-suffix.size());
            break;
        }
    }
    frame.function = trim(desc);
    if (frame.function == "(tail call)" && frame.scope.empty()) frame.scope = "tail call";
    return true;
}

void Diagnostics::parse(const string &line)
{
    if (line.empty()) { log.push("", ""); return; }
    static const regex prefix(R"(^\[([0-9]{2,4}:[0-9]{2}:[0-9]{2})\]: ?)");
    static const regex version(R"(^Version: ([0-9]{4,9})\s{0,32}$)");
    static const regex app(R"(^Steam AppBuildID: ([0-9]{1,12})\s{0,32}$)");
    static const regex active(R"(^\[StarveJIT\] Active: StarveJIT ([0-9.a-zA-Z_-]{1,32}) \([^)]{0,256}JIT=(ON|OFF))");
    static const regex companion_ver(R"(companion=([0-9.a-zA-Z_-]{1,32})\))");
    static const regex assertion_site_re(R"(([a-zA-Z0-9_./\\-]{1,160}\.(?:cpp|cc|c|h|hpp))\(([0-9]{1,7})\))");


    smatch m;
    const bool stamped = regex_search(line, m, prefix);
    if (stamped) stamp = m[1].str();
    const string body = stamped ? m.suffix().str() : line;

    const auto version_at = body.rfind(") Version:");
    const auto name_at = body.find(" (", 13);

    // Record every real log line into the repeat-folded real log tail.
    log.push(stamped ? stamp : "", body);

    const string tbody = trim(body);

    // Ignore CRSM (crash_recovery mod), Insight, and LogUpLoad formatted dump
    // blocks so non-fatal traces or re-dumps never emit bogus/duplicate issues.
    const bool logupload_start = stamped && tbody.find("ErrorTraceStart By LogUpLoad") != string::npos;
    if (logupload_start ||
        (stamped && (tbody == "----------Lua Error Start----------" ||
                     tbody.find("TRACEBACK\t#") == 0 ||
                     tbody.find("A crash has occured (THIS DOES NOT MEAN IT WAS INSIGHT") != string::npos ||
                     tbody.find("A crash has occurred (THIS DOES NOT MEAN IT WAS INSIGHT") != string::npos))) {
        if (collecting || header_pending) finish_trace();
        in_crsm_summary = true;
        crsm_stamp = logupload_start ? "L:" + stamp : stamp;
        prev_stamped_body.clear();
        prev_stamp.clear();
        prev_was_lifecycle = true;
        return;
    }
    if (in_crsm_summary) {
        const bool in_logupload = crsm_stamp.compare(0, 2, "L:") == 0;
        if ((!in_logupload && tbody == "----------Lua Error End----------") ||
            (in_logupload && tbody.find("ErrorTraceEnd By LogUpLoad") != string::npos)) {
            in_crsm_summary = false;
            crsm_stamp.clear();
            prev_stamped_body.clear();
            prev_stamp.clear();
            prev_was_lifecycle = true;
            return;
        }
        bool crsm_line = !stamped ||
            (!body.empty() && (body[0] == ' ' || body[0] == '\t' || body[0] == '#' || body[0] == '@'));
        if (!crsm_line && in_logupload) {
            crsm_line = tbody.empty() ||
                tbody.find("Level: ") == 0 ||
                tbody.find("LUA ERROR stack traceback:") == 0 ||
                tbody.find("stack traceback:") == 0;
        } else if (!crsm_line && stamp == crsm_stamp) {
            Frame crsm_f;
            string crsm_msg;
            crsm_line = body.find("[string \"") == 0 ||
                body.find("scripts/") == 0 ||
                tbody.find("LUA ERROR stack traceback:") == 0 ||
                body.find("ERROR\t") == 0 ||
                body.find("TRACEBACK\t") == 0 ||
                body.find("----------") == 0 ||
                tbody.find("[涉及模组") == 0 ||
                body.find(" (Insight)]:") != string::npos ||
                parse_lua_error_header(body, crsm_f, crsm_msg);
        }
        if (crsm_line) {
            prev_was_lifecycle = true;
            return;
        }
        in_crsm_summary = false;
        crsm_stamp.clear();
    }

    const bool plain_trace = (tbody == "stack traceback:");

    // Ignore multiline embedded debug.traceback() printed inside stacktrace.lua's
    // own "inCaseOfPanic = ..." local variable so one traceback never splits into two.
    if (collecting && !stamped && in_panic_var) {
        if (body.find("LUA ERROR stack traceback:") == 0 ||
            plain_trace ||
            (!body.empty() && body[0] == '\t')) {
            return;
        }
        in_panic_var = false;
    }

    // Handle plain Lua 5.1 "stack traceback:" explicitly: attach to an active
    // error header, or suppress standalone diagnostic print(debug.traceback())
    // blocks so indented frames never turn into fake LuaErrors.
    if (plain_trace) {
        if (stamped && collecting) finish_trace();
        if (collecting) return;
        if (header_pending && (!stamped || header_stamp.empty() || header_stamp == stamp)) {
            collecting = true;
            first_frame_seen = false;
            speculative_message = false;
            in_panic_var = false;
            header_pending = false;
            header_stamp.clear();
            header_from_string = false;
            header_wrapped = false;
            return;
        }
        if (header_pending) finish_trace();
        prev_stamped_body.clear();
        prev_stamp.clear();
        prev_was_lifecycle = true;
        return;
    }

    if (body.find("LUA ERROR stack traceback:") == 0) {
        if (collecting) finish_trace();
        collecting = true;
        first_frame_seen = false;
        speculative_message = false;
        in_panic_var = false;
        if (!header_pending && current.message.empty() && !prev_stamped_body.empty() &&
            !prev_was_lifecycle && !stamp.empty() && prev_stamp == stamp) {
            current.message = prev_stamped_body;
            speculative_message = true;
        }
        header_pending = false;
        header_stamp.clear();
        header_from_string = false;
        header_wrapped = false;
        return;
    }

    if (stamped && collecting) {
        finish_trace();
    }

    if (collecting) {
        // Check local variable lines printed indented under a stack frame:
        //   "    inst = 100042 - wilson (valid:true)"
        if (!body.empty() && (body[0] == ' ' || body[0] == '\t') && !current.frames.empty()) {
            auto first = body.find_first_not_of(" \t");
            string t = first == string::npos ? "" : body.substr(first);
            auto eq = t.find(" = ");
            if (eq != string::npos && eq > 0) {
                string var_name = t.substr(0, eq);
                auto &vars = current.frames.back().vars;
                vars.emplace_back(var_name, t.substr(eq+3));
                in_panic_var = (var_name == "inCaseOfPanic");
                return;
            }
        }
        Frame f;
        if (parse_traceback_frame(body, f)) {
            if (current.frames.size()==1 && !first_frame_seen && current.frames.back().location() == f.location()) {
                if (current.frames.back().function.empty()) current.frames.back().function = f.function;
                if (current.frames.back().scope.empty()) current.frames.back().scope = f.scope;
            } else {
                current.frames.push_back(move(f));
            }
            first_frame_seen = true;
            speculative_message = false;
            return;
        }
        // Capture an error message printed immediately after "LUA ERROR stack traceback:"
        // before any stack frames, overriding any speculative same-second fallback.
        if (!first_frame_seen && current.frames.empty() && !tbody.empty() &&
            tbody != "stack traceback:" &&
            (current.message.empty() || speculative_message)) {
            string msg;
            if (parse_lua_error_header(body, f, msg)) {
                current.message = move(msg);
                current.frames.push_back(move(f));
            } else {
                current.message = tbody;
            }
            speculative_message = false;
            return;
        }
        // If a genuine new non-indented unstamped error header arrives after we
        // already saw traceback frames, commit the finished trace and start the
        // new header instead of silently dropping it.
        if (first_frame_seen && !body.empty() && body[0] != ' ' && body[0] != '\t') {
            string msg;
            bool from_str = false;
            bool wrapped = false;
            if (parse_lua_error_header(body, f, msg, &from_str, &wrapped)) {
                finish_trace();
                current = {};
                current.message = move(msg);
                current.frames.push_back(move(f));
                header_pending = true;
                header_stamp.clear();
                header_from_string = from_str;
                header_wrapped = wrapped;
                prev_was_lifecycle = false;
                prev_stamped_body.clear();
                prev_stamp.clear();
                return;
            }
        }
        return;
    }

    // Recognize unstamped [string "..."] error headers (e.g. immediately after
    // "MOD ERROR: ..." or nested inside a modimport error header) before
    // dropping unstamped non-error lines. Clear prev_stamped_body/prev_stamp so
    // an intervening unstamped dump cannot leak a prior stamped line into a
    // later unstamped traceback.
    if (!stamped) {
        Frame f;
        string msg;
        bool from_str = false;
        bool wrapped = false;
        if (parse_lua_error_header(body, f, msg, &from_str, &wrapped)) {
            // Chain consecutive outer modimport header -> inner error header
            // rather than emitting the outer wrapper as a separate 1-frame error;
            // commit any other pending header so consecutive unstamped errors
            // are never silently dropped.
            bool chain_nested = header_pending &&
                current.message.find("Error in modimport") != string::npos;
            if (header_pending && !chain_nested) {
                finish_trace();
            }
            current = {};
            current.message = move(msg);
            current.frames.push_back(move(f));
            header_pending = true;
            header_stamp.clear();
            header_from_string = from_str;
            header_wrapped = wrapped || (chain_nested && header_wrapped);
            prev_was_lifecycle = false;
        }
        prev_stamped_body.clear();
        prev_stamp.clear();
        return;
    }

    // Track remote console commands so same-second header-only pcall errors
    // from ExecuteConsoleCommand() (with no stack traceback) are suppressed.
    if (is_remote_execute_line(tbody)) {
        if (header_pending) finish_trace();
        last_remote_exec_stamp = stamp;
        prev_stamped_body.clear();
        prev_stamp.clear();
        prev_was_lifecycle = true;
        return;
    }

    // Check if this stamped line is a Lua error header (usually immediately before traceback).
    {
        Frame f;
        string msg;
        bool from_str = false;
        bool wrapped = false;
        if (parse_lua_error_header(body, f, msg, &from_str, &wrapped)) {
            // Chain consecutive outer modimport header -> inner error header
            // rather than emitting the outer wrapper as a separate 1-frame error.
            bool chain_nested = header_pending &&
                current.message.find("Error in modimport") != string::npos;
            if (header_pending && !chain_nested) {
                finish_trace();
            }
            current = {};
            current.message = move(msg);
            current.frames.push_back(move(f));
            header_pending = true;
            header_stamp = stamp;
            header_from_string = from_str;
            header_wrapped = wrapped || (chain_nested && header_wrapped);
            prev_stamped_body.clear();
            prev_stamp.clear();
            prev_was_lifecycle = true;
            return;
        }
    }

    // If a previous stamped line looked like a Lua error header without a following
    // traceback, commit it now before parsing the next stamped line.
    if (header_pending) {
        finish_trace();
    }

    // Never let CRSM wrappers, #-prefixed dumps, or indented local-variable
    // continuations ("   waiting2hm = table: ...") poison prev_stamped_body.
    bool non_error_dump = tbody == "[CRSM] OnDisplayError" ||
        (!body.empty() && (body[0] == ' ' || body[0] == '\t' || body[0] == '#' || body[0] == '@'));
    if (non_error_dump) {
        prev_was_lifecycle = true;
    } else {
        prev_stamp = stamp;
        prev_stamped_body = tbody;
        prev_was_lifecycle = false;
    }

    if (regex_match(body, m, version)) {
        build = m[1].str();
        mods.clear();
        companion = "unknown";
        prev_was_lifecycle = true;
    } else if (regex_match(body, m, app)) {
        steam_build = m[1].str();
        prev_was_lifecycle = true;
    } else if (!body.compare(0,13,"Loading mod: ") && name_at != string::npos &&
               version_at != string::npos && version_at >= name_at+2) {
        string id = trim(body.substr(13,name_at-13));
        string name = trim(body.substr(name_at+2,version_at-name_at-2));
        string ver = trim(body.substr(version_at+10));
        if (ver.empty()) ver = "unknown";
        prev_was_lifecycle = true;
        if (id == "workshop-3853257361" || name == "StarveJIT") {
            companion = ver;
            return;
        }
        if (mods.size() < 512 || mods.count(id)) {
            mods[id] = {ver, name};
        }
    } else if (regex_search(body, m, active)) {
        engine = m[1].str();
        jit = m[2].str();
        if (regex_search(body, m, companion_ver)) companion = m[1].str();
        prev_was_lifecycle = true;
    } else if (body.find("Threaded Renderer: ") == 0) {
        threaded_renderer = body.find("ENABLED") != string::npos ? "on" : "off";
        prev_was_lifecycle = true;
    } else if (body.find("GL_RENDERER: ") == 0) {
        gl_renderer = trim(body.substr(13));
        prev_was_lifecycle = true;
    } else if (body.find("Assert failure") == 0) {
        // Keep the full verbatim assertion message (trimming trailing ": Trace follows...").
        string full = body;
        auto tail_pos = full.find(": Trace follows");
        if (tail_pos != string::npos) full.resize(tail_pos);
        assertion = trim(full);
        if (regex_search(body, m, assertion_site_re)) {
            string path = m[1].str();
            auto slash = path.find_last_of("/\\");
            string leaf = slash == string::npos ? path : path.substr(slash + 1);
            assertion_site = leaf + ":" + m[2].str();
        } else {
            assertion_site = "unknown";
        }
    } else if (auto end = body.rfind(".dmp written"); end != string::npos) {
        dump_written = true;
        // DST logs either a basename or a path, sometimes after a label.
        // Keep drive letters and spaces intact.
        auto label = body.rfind(": ",end);
        size_t start = label == string::npos ? 0 : label+2;
        dump_path = trim(body.substr(start,end+4-start));
    } else {
        for (string_view prefix : {"AnimationFile::LoadFile Failed to open ",
                                   "Error: Could not find file: ", "Could not load atlas "}) {
            if (body.compare(0,prefix.size(),prefix)==0) {
                last_asset = trim(body.substr(prefix.size()));
                return;
            }
        }
        if (tbody.find("Reset() returning") == 0 || tbody.find("LOAD BE: done") == 0 ||
            tbody.find("Online Server Started on port:") == 0 || tbody.find("Lan Server Started on port:") == 0 ||
            tbody.find("Sim unpaused") == 0) ready = true;
        if (tbody.find("Online Server Started on port:") == 0 ||
            tbody.find("Lan Server Started on port:") == 0)
            session = role == "client" ? "self-hosted" : "dedicated";
        if (tbody.find("[Connect] Init client connection") == 0) {
            session = "joining";
            phase = "Connecting";
            prev_was_lifecycle = true;
        }
        if (tbody.find("Load FE") == 0 && role == "client") {
            session = "menu";
            lua_closed = false;
            teardown_done = false;
        }
        if (tbody.find("Reset() returning") == 0 || tbody.find("Starting Up") == 0) {
            lua_closed = false;
            teardown_done = false;
        }
        if (tbody == "~ShardLuaProxy()" || tbody == "~NetworkLuaProxy()" ||
            tbody == "~SimLuaProxy()" || tbody.find("[Shard] Stopping shard mode") == 0) {
            prev_was_lifecycle = true;
        }
        if (tbody.find("lua_close took ") == 0) {
            lua_closed = true;
            prev_was_lifecycle = true;
            // Full-process teardown (~cDontStarveGame) logs ~ShardLuaProxy(),
            // ~NetworkLuaProxy(), or "[Shard] Stopping shard mode" right before
            // lua_close, unlike mid-session Reset() which only logs ~SimLuaProxy().
            const string recent = log.render(4096);
            size_t end = recent.size();
            while (end > 0 && recent[end - 1] == '\n') --end;
            bool skipped_current = false;
            for (int scanned = 0; end > 0 && scanned < 40;) {
                size_t nl = recent.rfind('\n', end - 1);
                size_t start = (nl == string::npos) ? 0 : nl + 1;
                string_view l(recent.data() + start, end - start);
                end = (nl == string::npos) ? 0 : nl;
                if (l.size() >= 11 && l[0] == '[') {
                    auto close = l.find("]:");
                    if (close != string_view::npos && close <= 11) {
                        l.remove_prefix(close + 2);
                        if (!l.empty() && l.front() == ' ') l.remove_prefix(1);
                    }
                }
                while (!l.empty() && (l.front() == ' ' || l.front() == '\t')) l.remove_prefix(1);
                while (!l.empty() && (l.back() == ' ' || l.back() == '\t' || l.back() == '\r')) l.remove_suffix(1);
                if (!skipped_current) {
                    skipped_current = true;
                    if (l.rfind("lua_close took ", 0) == 0) continue;
                }
                ++scanned;
                if (l.rfind("Reset() returning", 0) == 0 ||
                    l.rfind("Load FE", 0) == 0 ||
                    l.rfind("Starting Up", 0) == 0 ||
                    l.rfind("lua_close took ", 0) == 0)
                    break;
                if (l == "~ShardLuaProxy()" ||
                    l == "~NetworkLuaProxy()" ||
                    l.rfind("[Shard] Stopping shard mode", 0) == 0 ||
                    l.rfind("~ShardLuaProxy()  [x", 0) == 0 ||
                    l.rfind("~NetworkLuaProxy()  [x", 0) == 0) {
                    teardown_done = true;
                    break;
                }
            }
        }
        if (lua_closed && tbody.find("[Steam] Auth ticket cancelled") == 0) {
            teardown_done = true;
            prev_was_lifecycle = true;
        }
        if (tbody.find("Shutting down") == 0 ||
            tbody.find("Parent process is dead, exiting") == 0 ||
            tbody.find("!!!! Your Server Will Not Start !!!!") == 0) shutting_down = true;
        if (tbody.find("Sim paused") == 0) paused = true;
        if (tbody.find("Sim unpaused") == 0) paused = false;
        for (auto step : {"Starting Up", "LOADING LUA SUCCESS", "LOADING LUA", "Load FE: done", "Load FE",
                          "Loading world", "LOAD BE: done", "LOAD BE", "Reset() returning",
                          "Starting Dedicated Server Game", "Begin Session", "Loading Nav Grid",
                          "MiniMapComponent::AddAtlas", "Deserializing tile data",
                          "WorldSim::SimThread::Main() complete", "Movement prediction enabled",
                          "Sim paused", "Sim unpaused", "Shutting down"}) {
            if (tbody.find(step) == 0) {
                phase = step;
                prev_was_lifecycle = true;
                break;
            }
        }
    }
}
