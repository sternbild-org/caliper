// Saves and restores the session document, previews and history.
// The session drain publishes immutable snapshots. The writer owns the queue and the worker thread.
#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace caliper_builder {

// One worker writes the latest complete session state. The drain publishes
// new versions of the document, previews, history stacks and changed records.
// It never edits a published version. A reference count of one cannot order
// the last read on another thread before an edit.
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
    bool closed_ = false;
    std::thread worker_;
};

}  // namespace caliper_builder
