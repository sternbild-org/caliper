#include "app/api/app_api.h"
#include "cli/cli.h"
#include "protocol/env_gen.h"

#include <cstdlib>
#include <cstring>

namespace caliper_host {
bool check_startup(const CommandLine&) { return true; }

bool api_wanted(const CommandLine& cl) {
    if (cl.api) return true;
    const char* v = std::getenv(caliper_env::kApi);
    return v && std::strcmp(v, "1") == 0;
}
}  // namespace caliper_host
