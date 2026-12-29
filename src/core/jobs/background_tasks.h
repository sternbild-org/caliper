// BackgroundTasks starts asynchronous tasks and waits for them as a group.
// The owner signals cancellation before join. A caller can abandon a result
// without blocking the frame that must answer a worker's command.
#pragma once

#include <algorithm>
#include <chrono>
#include <future>
#include <mutex>
#include <utility>
#include <vector>

namespace caliper {

class BackgroundTasks {
public:
    ~BackgroundTasks() { join(); }

    template <typename Work>
    void start(Work work) {
        std::lock_guard<std::mutex> lock(mutex_);
        workers_.erase(std::remove_if(workers_.begin(), workers_.end(), [](auto& worker) {
            return worker.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        }), workers_.end());
        workers_.push_back(std::async(std::launch::async, std::move(work)));
    }

    void join() {
        std::vector<std::future<void>> workers;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            workers.swap(workers_);
        }
        for (auto& worker : workers) worker.wait();
    }

private:
    std::mutex mutex_;
    std::vector<std::future<void>> workers_;
};

}  // namespace caliper
