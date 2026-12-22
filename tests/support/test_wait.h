#pragma once
// Factor for existing waits in tests.
//
// The default factor for scaled_wait() is 1. tools/sanitize.sh sets it to 4.
// This factor applies only to waits that call scaled_wait().
// CTest entries use TIMEOUT 0 to disable the CTest timeout.
//
// For new and changed tests, wait for the event that proves the behavior.
#include <chrono>
#include <fstream>
#include <future>
#include <string>
#include <utility>

#ifndef CALIPER_TEST_TIMEOUT_SCALE
#define CALIPER_TEST_TIMEOUT_SCALE 1
#endif

namespace caliper_test {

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

// The time after which a test counts as stuck. Rust libtest,
// library/test/src/time.rs, TEST_WARN_TIMEOUT_S. The long-test notice
// (test_notice.h) and the end of a child process (test_proc.h) use it.
constexpr std::chrono::seconds kStuck{60};

constexpr int kWaitScale = CALIPER_TEST_TIMEOUT_SCALE;

// `bound` is a count of milliseconds or seconds, or a std::chrono duration.
template <typename T>
constexpr T scaled_wait(T bound) {
    return bound * kWaitScale;
}

}   // namespace caliper_test
