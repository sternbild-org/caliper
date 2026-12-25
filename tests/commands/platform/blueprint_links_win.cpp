#include "blueprint_links.h"

namespace caliper_test {
// A Windows checkout does not grant the privilege to create symbolic links.
void linked_instrument(const std::filesystem::path&, const std::filesystem::path&) {}
std::vector<std::string> linked_blueprints(const std::filesystem::path&, const std::filesystem::path&) {
    return {};
}
}
