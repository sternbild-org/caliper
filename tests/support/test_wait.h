#pragma once
// Factor for existing waits in tests.
//
// The default factor for scaled_wait() is 1. tools/sanitizers/sanitize.sh sets it to 4.
// This factor applies only to waits that call scaled_wait().
// CTest entries use TIMEOUT 0 to disable the CTest timeout.
//
// For new and changed tests, wait for the event that proves the behavior.
#include <fstream>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

#ifndef CALIPER_TEST_TIMEOUT_SCALE
#define CALIPER_TEST_TIMEOUT_SCALE 1
#endif

namespace caliper_test {

// A live fixture changes its configuration on the same drain as its clients.
template<class Session, class F>
auto on_drain(Session& session, F configure) {
    auto task = std::make_shared<std::packaged_task<decltype(configure())()>>(std::move(configure));
    auto result = task->get_future();
    session.queue().post_reply([task] { (*task)(); });
    return result.get();
}

// HTTP fixtures use different credentials and transports. The cursor and
// receipt have the same format for a direct command and an approval answer.
template<class Json, class Read>
void follow_command_job(Json& response, Read read) {
    if (!response.value("ok", false) || !response.at("result").contains("job")) return;
    const auto job = response.at("result").at("job");
    const Json snapshot{{"job", job}, {"snapshot", true}};
    auto query = snapshot;
    for (;;) {
        const auto page = read(query);
        if (page.at("lost") != 0) {
            query = snapshot;
            continue;
        }
        const auto& events = page.at("events");
        for (const auto& event : events) {
            if (event.at("state") == "done") {
                response["result"] = event.at("result");
                return;
            }
            if (event.contains("code")) {
                response.erase("result");
                response["ok"] = false;
                response["error"] = {{"code", event.at("code")}, {"message", event.at("reason")}, {"where", event.at("where")}};
                return;
            }
        }
        if (events.empty() || events.back().at("state") == "removed")
            throw std::runtime_error("The command job left the tray before its end arrived.");
        query = {{"job", job}, {"cursor", page.at("cursor")}, {"session", page.at("session")}, {"follow", true}};
    }
}

// One producer reports the first publication or exit. A read error or
// incomplete line must also release the reader. Only the producer sets done_.
class PublishedLine {
public:
    void published(const std::string& path, std::streamoff offset = 0) {
        if (done_) return;
        std::ifstream file(path, std::ios::binary);
        file.seekg(offset);
        std::string line;
        if (!std::getline(file, line) || file.eof()) line.clear();
        done_ = true;
        result_.set_value(std::move(line));
    }
    void failed() {
        if (!std::exchange(done_, true)) result_.set_value({});
    }
    std::string wait() { return result_.get_future().get(); }

private:
    bool done_ = false;
    std::promise<std::string> result_;
};

constexpr int kWaitScale = CALIPER_TEST_TIMEOUT_SCALE;

// `bound` is a count of milliseconds or seconds, or a std::chrono duration.
template <typename T>
constexpr T scaled_wait(T bound) {
    return bound * kWaitScale;
}

}   // namespace caliper_test
