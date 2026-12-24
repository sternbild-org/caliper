#include "agent/mcp/tests/platform/links.h"

namespace fs = std::filesystem;
const char* make_resource_links(const fs::path&, const fs::path&, const fs::path&) {
    // An ordinary Windows account can lack symbolic link privileges.
    return "";
}
