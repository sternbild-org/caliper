// Save and restore one variable for a test. Run before concurrent environment
// access. A missing value removes the variable until the scope ends.
#pragma once

#include "protocol/platform/process.h"
#include <cstdlib>
#include <optional>
#include <string>

namespace caliper_test {
class ScopedEnv {
public:
    explicit ScopedEnv(const char* name) : key_(name) {
        if (const char* previous = std::getenv(name)) old_ = previous;
    }
    ScopedEnv(const char* name, const char* value) : ScopedEnv(name) {
        set(value);
    }
    void set(const char* value) const { caliper::platform::set_environment(key_.c_str(), value); }
    ~ScopedEnv() {
        caliper::platform::set_environment(key_.c_str(), old_ ? old_->c_str() : nullptr);
    }
    ScopedEnv(const ScopedEnv&) = delete;
    ScopedEnv& operator=(const ScopedEnv&) = delete;

private:
    std::string key_;
    std::optional<std::string> old_;
};
}  // namespace caliper_test
