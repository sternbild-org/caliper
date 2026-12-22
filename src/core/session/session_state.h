#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace caliper_builder {

// One worker writes the latest complete session state. A change during a write
// requests a fresh snapshot after that write finishes.
class SessionStateWriter {
public:
    explicit SessionStateWriter(std::function<void(const std::string&)> report);
    ~SessionStateWriter();
    void schedule(std::function<void()> snapshot);
    void retry();
    void close();

private:
    std::mutex mutex_;
    std::condition_variable wake_;
    std::function<void()> pending_;
    std::function<void()> failed_;
    // Only the drain releases snapshots. A shared pointer's use_count() cannot
    // establish that a writer on another thread finished its last read.
    std::vector<std::function<void()>> finished_;
    bool closed_ = false;
    std::thread worker_;
};

}  // namespace caliper_builder
