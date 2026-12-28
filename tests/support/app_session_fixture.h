// A frame loop and command helpers for AppSession tests.
#pragma once

#include "app/builder/app_session.h"
#include "core/commands/command.h"
#include "core/jobs/job_system.h"
#include "core/session/session.h"

#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace caliper_test {

// The app's frame loop, faked: frame() between two "frames" on a thread of its
// own, and the read-back of a capture after the frame that follows its request.
struct FrameLoop {
    caliper_host::JobSystem jobs;
    caliper_host::AppSession session;
    std::thread thread;
    std::thread::id frame_id;
    std::atomic<bool> stop{false};
    std::mutex frame_mutex;
    std::condition_variable changed;
    bool started = false;
    std::atomic<uint64_t> frames{0};
    std::atomic<bool> capture_armed{false};
    std::atomic<int> capture_requests{0};
    std::mutex m;
    std::vector<std::array<std::string, 3>> activity;
    std::ostringstream err;   // read only after finish()

    void run(caliper_host::AppSession::Options o, caliper_host::AppSession::Hooks h = {});

    template <class Ready>
    void wait_until(Ready ready) {
        std::unique_lock<std::mutex> lock(frame_mutex);
        changed.wait(lock, ready);
    }

    // The frame adopts the open result. A zero limit reads that result without another wait.
    caliper_builder::Session* open_wait();
    caliper_builder::Session& open();

    // A closed job system refuses each new worker.
    void close_jobs();
    void finish();
    std::vector<std::array<std::string, 3>> lines();
    ~FrameLoop();
};

// Activity displays a leading home directory as "~". Diagnostic logs retain the full path.
std::string activity_path(const std::string& path);

// The arguments of panel.create for one text panel.
nlohmann::json note_args(const std::string& text = "a note");

caliper_host::AppSession::Options options(const std::string& workspace, bool chosen = true);
caliper_builder::CommandResult call(caliper_builder::Session& s, caliper_builder::CommandInvocation i);

}  // namespace caliper_test
