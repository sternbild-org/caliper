#pragma once
// Restore the process environment when a test ends, even after a failed assertion.
#include <cstdlib>
#include <optional>
#include <string>

namespace caliper_test {

class ScopedEnv {
public:
    ScopedEnv(const char* name, const char* value) : key(name) {
        if (const char* current = std::getenv(name)) old_val = current;
        assign(value);
    }
    ~ScopedEnv() { assign(old_val ? old_val->c_str() : nullptr); }

    ScopedEnv(const ScopedEnv&) = delete;
    ScopedEnv& operator=(const ScopedEnv&) = delete;

private:
    std::string key;
    std::optional<std::string> old_val;

    void assign(const char* value) const {
#ifdef _WIN32
        _putenv_s(key.c_str(), value ? value : "");
#else
        if (value) setenv(key.c_str(), value, 1);
        else unsetenv(key.c_str());
#endif
    }
};

}  // namespace caliper_test
