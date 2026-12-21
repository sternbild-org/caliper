// Linux and Windows poll independent pressure sources. Each monitor owns
// one worker. Stop wakes the worker and waits for any active sample.
#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace caliper_host::pressure_detail {
class Poller {
public:
    template<class Sample>
    void start(Sample sample) {
        worker_ = std::thread([this, sample] {
            std::unique_lock<std::mutex> lock(mu_);
            // Sample twice per second to track changes within a PSI window.
            while (!stop_.wait_for(lock, std::chrono::milliseconds(500), [&] { return stopped_; })) {
                lock.unlock();
                sample();
                lock.lock();
            }
        });
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(mu_);
            stopped_ = true;
        }
        stop_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

private:
    std::mutex mu_;
    std::condition_variable stop_;
    bool stopped_ = false;
    std::thread worker_;
};
}  // namespace caliper_host::pressure_detail
