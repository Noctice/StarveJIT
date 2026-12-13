#pragma once
#include "report.hpp"
#include <condition_variable>
#include <mutex>
#include <thread>

// Only immutable, finished envelopes cross the thread boundary. The
// observer can keep sampling hangs and crashes during network timeouts.
class Delivery {
public:
    Delivery();
    ~Delivery();
    bool send(const Diagnostics &state, const std::string &kind,
              const std::string &reason, const std::string &fingerprint_key,
              unsigned uptime, const LuaFault *lua);
private:
    struct Pending { std::string id, kind, wire; };
    void run();
    std::mutex lock;
    std::condition_variable changed;
    std::deque<Pending> queue;
    bool closing = false;
    std::thread worker;
};
