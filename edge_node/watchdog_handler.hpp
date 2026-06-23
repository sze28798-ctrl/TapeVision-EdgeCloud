#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

class WatchdogHandler {
public:
    explicit WatchdogHandler(uint64_t timeout_ms = 3000);
    ~WatchdogHandler();

    WatchdogHandler(const WatchdogHandler&) = delete;
    WatchdogHandler& operator=(const WatchdogHandler&) = delete;

    inline void kick_watchdog(const std::string& thread_name) {
        const uint64_t now = now_ms();
        total_kicks_.fetch_add(1, std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(mutex_);
        thread_ticks_[thread_name] = now;
    }

    void register_thread(const std::string& thread_name);
    void start();
    void shutdown();

private:
    static uint64_t now_ms();
    void monitor_loop();

    const uint64_t timeout_ms_;
    std::atomic<uint64_t> total_kicks_;
    std::atomic<bool> stopping_;
    std::thread monitor_;
    std::mutex mutex_;
    std::unordered_map<std::string, uint64_t> thread_ticks_;
};
