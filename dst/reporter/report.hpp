#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;

struct Frame {
    std::string file;
    int line = 0;
    std::string function;
    std::string location() const { return file + ":" + std::to_string(line); }
};

struct LuaFault {
    std::string category;
    std::vector<Frame> frames;
    unsigned occurrences = 1;
    std::string reason() const;
};

struct NativeSite {
    std::string image;
    std::string debug_id;
    unsigned size = 0;
    unsigned offset = 0;
    std::string reason;
    std::string status;
    // Only populated for a validated, current-process minidump in detailed mode.
    std::vector<char> dump;
};

struct Mod {
    std::string version;
    std::string name;
};

struct Activity {
    std::string time;
    std::string message;
    unsigned count;
};

struct Diagnostics {
    std::string role;
    std::string jit;
    std::string build = "unknown";
    std::string companion = "unknown";
    std::string engine;
    std::string steam_build;
    std::string phase = "startup";
    std::string session;
    std::string shard;
    std::string threaded_renderer;
    std::string renderer;
    std::string last_asset;
    std::map<std::string, Mod> mods;
    std::vector<Activity> history;
    std::vector<LuaFault> pending;
    NativeSite native;
    std::string assertion;
    std::string exit_code;
    unsigned peak_mib = 0;
    unsigned working_mib = 0;
    unsigned cpu_seconds = 0;
    unsigned hang_seconds = 0;
    bool dump_written = false;
    bool shutting_down = false;
    bool ready = false;

    void parse(const std::string &line);
    bool has_lua() const { return collecting || !pending.empty(); }
    void finish_trace();
    void record(const std::string &message);

private:
    std::string stamp;
    LuaFault current;
    bool collecting = false;
};

bool init_reporting(const std::string &dsn, const fs::path &cache, bool development, bool detailed);
void send_report(const Diagnostics &state, const std::string &kind,
                 const std::string &reason, unsigned uptime, const LuaFault *lua);
void close_reporting();
