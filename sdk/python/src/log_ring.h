// LogRing keeps the latest messages from the native core on any thread.
// Its mutex protects the lines. Readers get copies. Echo only mirrors
// the message to stderr and does not affect error handling.
#pragma once

#include "protocol/base/thread_safety.h"

#include <cstddef>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace caliper_py {

class LogRing {
public:
    explicit LogRing(const char* echo);
    static void receive(void* data, int level, const char* msg);
    void push(int level, const char* msg);
    std::vector<std::string> lines() const;
    std::string last() const;

private:
    static constexpr size_t kCapacity = 512;
    const bool echo_;
    mutable std::mutex mu_;
    std::deque<std::string> lines_ CALIPER_GUARDED_BY(mu_);
};

}  // namespace caliper_py
