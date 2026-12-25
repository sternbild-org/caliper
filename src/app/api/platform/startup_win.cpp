#include "app/api/app_api.h"
#include "cli/cli.h"
#include "core/names_gen.h"
#include "protocol/env_gen.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace caliper_host {
bool check_startup(const CommandLine& cl) {
    // What the Windows build refuses for now (cli.h), before anything
    // starts. CALIPER_API, a setting rather than this command line's request,
    // is said to be ignored, and the app starts without the API.
    if (const char* what = caliper_host::windows_unavailable(cl)) {
        std::fprintf(stderr, "caliper: %s\n", caliper_host::windows_unavailable_message(what).c_str());
        return false;
    }
    if (const char* v = std::getenv(caliper_env::kApi); v && std::strcmp(v, "1") == 0) {
        const std::string api_name(caliper_names::kProductHttpApiTitle);
        std::fprintf(stderr, "caliper: %s is ignored: %s\n", caliper_env::kApi,
                     caliper_host::windows_unavailable_message(api_name.c_str()).c_str());
    }
    return true;
}

// An explicit request is an error at startup. The environment cannot enable the server.
bool api_wanted(const CommandLine& cl) { return cl.api; }
}  // namespace caliper_host
