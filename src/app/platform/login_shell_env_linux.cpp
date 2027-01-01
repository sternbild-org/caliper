// Linux startup keeps the inherited environment. No shell runs and the
// result records no attempt or error.
#include "app/platform/login_shell_env.h"

namespace caliper_host {

bool should_load_login_shell_env() {
    return false;
}

LoginShellResult load_login_shell_environment(const LoginShellOptions&) {
    return LoginShellResult{};
}

}  // namespace caliper_host
