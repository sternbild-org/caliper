// Unit tests for caliper_host login-shell environment loading.
#include <doctest/doctest.h>

#include "protocol/env_gen.h"
#include "app/platform/login_shell_env.h"
#include "../../../../tests/support/test_wait.h"


TEST_CASE("login_shell_env: defaults and non-Apple no-op") {
    CHECK(caliper_host::kLoginShellTimeoutMs == 2000);
    CHECK(caliper_host::LoginShellOptions{}.timeout_ms == caliper_host::kLoginShellTimeoutMs);
    CHECK_FALSE(caliper_host::should_load_login_shell_env());
    const auto res = caliper_host::load_login_shell_environment();
    CHECK_FALSE(res.ran);
    CHECK_FALSE(res.ok);
    CHECK_FALSE(res.timed_out);
    CHECK(res.applied_count == 0);
}
