#include "watchdog_handler.hpp"

#include <iostream>

WatchdogHandler::WatchdogHandler(uint64_t timeout_ms)
    : timeout_ms_(timeout_ms),
      total_kicks_(0),
      stopping_(false) {}

WatchdogHandler::~WatchdogHandler() {
    shutdown();
}

void WatchdogHandler::register_thread(const std::string& thread_name) {
    std::lock_guard<std::mutex> lock(mutex_);
    thread_ticks_[thread_name] = now_ms();
}

void WatchdogHandler::start() {
    if (!monitor_.joinable()) {
        stopping_.store(false, std::memory_order_release);
        monitor_ = std::thread(&WatchdogHandler::monitor_loop, this);
    }
}

void WatchdogHandler::shutdown() {
    stopping_.store(true, std::memory_order_release);
    if (monitor_.joinable()) {
        monitor_.join();
    }
}

uint64_t WatchdogHandler::now_ms() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

void WatchdogHandler::monitor_loop() {
    while (!stopping_.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        const uint64_t now = now_ms();

        std::lock_guard<std::mutex> lock(mutex_);
        for (std::unordered_map<std::string, uint64_t>::const_iterator it = thread_ticks_.begin();
             it != thread_ticks_.end();
             ++it) {
            const uint64_t elapsed = now - it->second;
            if (elapsed > timeout_ms_) {
                std::cerr << "[Watchdog] thread timeout: name=" << it->first
                          << ", inactive_ms=" << elapsed
                          << ", total_kicks=" << total_kicks_.load(std::memory_order_relaxed)
                          << std::endl;
            }
        }
    }
}
