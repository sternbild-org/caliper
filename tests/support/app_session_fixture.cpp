// The frame loop and command helpers for AppSession tests.
#include "support/app_session_fixture.h"

#include "app/builder/app_session.h"
#include "core/commands/command.h"
#include "core/commands/queue.h"
#include "core/jobs/job_system.h"
#include "core/session/session.h"
#include "protocol/platform/process.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace caliper_test {

namespace cb = caliper_builder;
using caliper_host::AppSession;
using nlohmann::json;
using namespace std::chrono_literals;

void FrameLoop::run(AppSession::Options o, AppSession::Hooks h) {
    h.err = &err;
    h.log = [this](const std::string& e, const std::string& ob, const std::string& d) {
        std::lock_guard<std::mutex> lock(m);
        activity.push_back({e, ob, d});
    };
    h.run_job = [this](const std::string& label, std::function<void()> fn) {
        return jobs.submit(label, std::move(fn)).refusal;
    };
    if (!h.request_capture)
        h.request_capture = [this](auto) {
            capture_armed = true;
            ++capture_requests;
        };
    if (!h.encode_png)
        h.encode_png = [](const uint8_t*, uint32_t w, uint32_t hh, std::string* png) {
            *png = "PNG:" + std::to_string(w) + "x" + std::to_string(hh);
            return true;
        };
    thread = std::thread([this, o, h]() mutable {
        frame_id = std::this_thread::get_id();
        session.start(o, h);
        {
            std::lock_guard<std::mutex> lock(frame_mutex);
            started = true;
        }
        changed.notify_all();
        while (!stop) {
            session.frame();
            if (capture_armed.exchange(false)) session.capture_ready(4, 2, std::vector<uint8_t>(32, 7));
            {
                std::lock_guard<std::mutex> lock(frame_mutex);
                ++frames;
            }
            changed.notify_all();
        }
        session.close();   // on the frame thread, as the app does
    });
    wait_until([&] { return started; });
}

cb::Session* FrameLoop::open_wait() {
    session.ensure_open();
    wait_until([&] { return !session.opening(); });
    return session.wait_open(0ms);
}

cb::Session& FrameLoop::open() {
    cb::Session* s = open_wait();
    REQUIRE_MESSAGE(s != nullptr, session.open_error());
    return *s;
}

void FrameLoop::close_jobs() { jobs.cancel_all_and_join(/*keep_finished=*/true); }

void FrameLoop::finish() {
    stop = true;
    if (thread.joinable()) thread.join();
}

std::vector<std::array<std::string, 3>> FrameLoop::lines() {
    std::lock_guard<std::mutex> lock(m);
    return activity;
}

FrameLoop::~FrameLoop() { finish(); }

std::string activity_path(const std::string& path) {
    const char* home = std::getenv(caliper::platform::home_variable());
    if (!home || !*home) return path;
    std::string prefix(home);
    while (prefix.size() > 1 && (prefix.back() == '/' || prefix.back() == '\\')) prefix.pop_back();
    if (path == prefix) return "~";
    if (path.size() <= prefix.size() || path.compare(0, prefix.size(), prefix) != 0) return path;
    const char separator = path[prefix.size()];
    return separator == '/' || separator == '\\' ? "~" + path.substr(prefix.size()) : path;
}

json note_args(const std::string& text) {
    return {{"id", "note"}, {"primitive", "text"}, {"options", {{"text", text}}}};
}

AppSession::Options options(const std::string& workspace, bool chosen) {
    AppSession::Options o;
    o.workspace = workspace;
    o.chosen = chosen;
    o.from = chosen ? "--workspace" : "default";
    return o;
}

cb::CommandResult call(cb::Session& s, cb::CommandInvocation i) {
    auto f = s.queue().submit_following(std::move(i));
    f.wait();
    return f.get();
}

}  // namespace caliper_test
