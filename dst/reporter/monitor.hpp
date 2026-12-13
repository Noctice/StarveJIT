#pragma once
#include "report.hpp"
#include <memory>
#include <string_view>

struct Process {
    uint32_t pid;
    bool client;
    bool jit = false;
    bool fixture = false;
    uint64_t started_ms = 0;
    fs::path log;
    const SJSharedTelemetry *page = nullptr;

    Process(uint32_t id, bool is_client, fs::path path)
        : pid(id), client(is_client), log(std::move(path)) {}
    virtual ~Process() = default;
    virtual bool open(const fs::path &telemetry, Diagnostics &state) = 0;
    virtual bool wait(unsigned milliseconds) = 0;  // true after process exit
    virtual void sample(Diagnostics &state, bool exited) = 0;
    virtual bool stalled(const Diagnostics &state) = 0;
    virtual void diagnose(Diagnostics &state, bool hang, bool exited) = 0;
    virtual uint32_t exit_code() const = 0;
    virtual void cleanup() = 0;
    virtual void read_log(Diagnostics &state, bool exited) = 0;
    virtual uint64_t log_offset() const = 0;

    void snapshot(Diagnostics &state) const;
    bool valid_page() const;
};

std::unique_ptr<Process> make_process(uint32_t pid, bool client, const fs::path &log);
fs::path config_root();
fs::path cache_root();
fs::path executable();
std::string hexadecimal(uint64_t number, int width=0);

struct LogTail {
    uint64_t offset = 0;
    std::string partial;
    bool discard_line = false;
    void consume(Diagnostics &s, const char *buf, size_t size);
    void end(Diagnostics &s);
};

#ifdef _WIN32
int configure();
#endif
int set_enabled(bool enabled);

