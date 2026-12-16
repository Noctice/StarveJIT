#pragma once

#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../telemetry/sj_telemetry.h"

namespace fs = std::filesystem;

struct Frame {
    std::string file;
    int line = 0;
    std::string function;
    std::string scope;
    std::vector<std::pair<std::string, std::string>> vars;

    std::string location() const {
        if (line > 0) return file + ":" + std::to_string(line);
        return file;
    }
};

struct LuaFault {
    std::string message;
    std::vector<Frame> frames;
    unsigned occurrences = 1;

    std::string reason() const;
    std::string fingerprint_key() const;
};

struct NativeFrame {
    uint64_t addr = 0;
    std::string module;
    uint64_t offset = 0;
    std::string symbol;
    std::string region;
};

struct DebugImage {
    std::string type;       // "pe" or "elf"
    std::string code_file;
    std::string debug_id;
    std::string code_id;
    uint64_t image_addr = 0;
    uint64_t image_size = 0;
};

struct NativeSite {
    std::string image;
    std::string region;     // dst, starvejit, jit_trace_mcode, jit_mjit, jit_estub, trampoline, external_module, unknown
    std::string code_range;
    uint64_t fault_addr = 0;
    uint64_t pc = 0;
    unsigned size = 0;
    uint64_t offset = 0;
    std::string reason;
    std::string status;     // attached, captured, too-large, incomplete, none
    std::vector<NativeFrame> frames;
    std::vector<DebugImage> images;
    std::vector<char> dump;
    std::string extra_attachment_name;
    std::string extra_attachment_text;
};

struct Mod {
    std::string version;
    std::string name;
};

struct FoldedLine {
    std::string first_stamp;
    std::string last_stamp;
    std::string body;
    unsigned count = 1;
};

// Keeps the startup header + a bounded recent tail with consecutive and
// short-cycle (2-3 line) duplicate folding so logs carry full context with zero spam.
class FoldedLog {
public:
    static constexpr size_t kStartupCap = 80;
    static constexpr size_t kMaxTailBytes = 256 * 1024;
    static constexpr size_t kMaxTailLines = 2500;

    void push(const std::string &stamp, const std::string &raw_body);
    void reset();
    bool empty() const { return startup_.empty() && tail_.empty(); }
    std::string render(size_t limit = 0) const;

private:
    static std::string format_entry(const FoldedLine &e);
    void append_entry(std::deque<FoldedLine> &buf, size_t &bytes,
                      const std::string &stamp, const std::string &body,
                      bool bounded);

    std::deque<FoldedLine> startup_;
    std::deque<FoldedLine> tail_;
    size_t startup_bytes_ = 0;
    size_t tail_bytes_ = 0;
    size_t omitted_lines_ = 0;
    bool split_ = false;
};

struct SystemInfo {
    std::string platform_tag;   // "windows", "proton", "linux"
    std::string os_name;
    std::string os_version;
    std::string os_build;
    std::string wine_version;
    std::string cpu_model;
    int logical_cpus = 0;
    uint64_t ram_bytes = 0;
    uint64_t avail_ram_bytes = 0;
    std::string gpu_name;
    std::string gpu_driver;
};

struct TelemetrySnapshot {
    bool valid = false;
    uint32_t pid = 0;
    bool is_client = false;
    bool jit_requested = false;
    bool own_alloc = false;
    bool auto_gc = false;
    bool mjit_enabled = false;
    bool mjit_active = false;
    uint64_t exe_base = 0;
    uint64_t self_base = 0;
    uint64_t tick_count = 0;
    uint64_t lua_states_created = 0;
    uint64_t gc_total_bytes = 0;
    uint64_t mcode_total_bytes = 0;
    uint64_t mcode_free_bytes = 0;
    uint64_t traces_compiled = 0;
    uint64_t traces_aborted = 0;
    uint64_t traces_flushed = 0;
    uint32_t live_traces = 0;
    uint32_t jit_flags = 0;
    uint32_t last_trace_no = 0;
    uint32_t last_abort_code = 0;
    uint64_t mjit_compiled_funcs = 0;
    uint64_t mjit_failed_funcs = 0;
    uint64_t mjit_mcode_bytes = 0;
    uint64_t mjit_arenas = 0;
    std::string engine_version;
    std::string dst_build;
    std::string active_patches;
    std::string last_trace_loc;
    std::string starvejit_log_path;
    std::string panic_msg;
    std::vector<SJTelemetryRange> ranges;

    bool crash_recorded = false;
    uint32_t crash_signal = 0;
    int32_t crash_si_code = 0;
    uint64_t crash_fault_addr = 0;
    uint64_t crash_rip = 0;
    uint64_t crash_rsp = 0;
    uint64_t crash_rbp = 0;
    std::vector<uint64_t> crash_bt;
    bool crash_has_regs = false;
    uint64_t crash_regs[SJ_TELEMETRY_NUM_REGS] = {};
    std::vector<uint8_t> crash_mcode;
    int32_t crash_mcode_off = 0;
    uint32_t crash_trace_no = 0;
    std::string crash_trace_loc;

    // Classify an address against JIT/MJIT/estub/trampoline ranges.
    bool classify_code_addr(uint64_t addr, std::string &region,
                            std::string &label, std::string &range_desc,
                            uint64_t &rel_off) const;
};

struct Diagnostics {
    std::string role;               // "client" or "server"
    std::string jit;                // "ON" or "OFF"
    std::string build = "unknown";
    std::string companion = "unknown";
    std::string engine;
    std::string steam_build;
    std::string phase = "startup";
    std::string session;
    std::string shard;
    std::string threaded_renderer;
    std::string gl_renderer;
    std::string last_asset;
    std::map<std::string, Mod> mods;
    std::vector<LuaFault> pending;
    std::set<std::string> sent_lua_keys;
    NativeSite native;
    std::string assertion;          // full verbatim assertion text
    std::string assertion_site;     // file.cpp:line (for clean grouping)
    std::string exit_code;
    std::string third_party_dlls;
    unsigned working_mib = 0;
    unsigned peak_mib = 0;
    unsigned cpu_seconds = 0;
    unsigned hang_seconds = 0;
    bool dump_written = false;
    std::string dump_path;         // Hint from DST, validated by the platform reader.
    bool shutting_down = false;
    bool lua_closed = false;
    bool teardown_done = false;
    bool ready = false;
    bool paused = false;

    FoldedLog log;
    std::string starvejit_log;
    TelemetrySnapshot telemetry;
    SystemInfo sys;

    void parse(const std::string &line);
    bool has_lua() const { return collecting || header_pending || !pending.empty(); }
    void finish_trace();

private:
    std::string stamp;
    std::string prev_stamp;
    std::string prev_stamped_body;
    bool prev_was_lifecycle = false;
    LuaFault current;
    bool collecting = false;
    bool first_frame_seen = false;
    bool speculative_message = false;
    bool in_panic_var = false;
    bool header_pending = false;
    bool in_crsm_summary = false;
    std::string crsm_stamp;
    std::string last_remote_exec_stamp;
    std::string header_stamp;
    bool header_from_string = false;
    bool header_wrapped = false;
};

std::string normalize_for_fingerprint(const std::string &text);

bool reporting_enabled();
bool init_reporting(const std::string &dsn, const fs::path &cache, bool development);
std::string envelope(const Diagnostics &state, const std::string &kind,
                     const std::string &reason, const std::string &fingerprint_key,
                     unsigned uptime, const LuaFault *lua, const std::string &id,
                     const std::string &environment, const std::string &dsn);
