#include "sending_support.h"

// Windows files inherit the access list of their directory.
void check_link_access(const std::filesystem::path&) {}
std::optional<int> run_role(int, char**) { return std::nullopt; }
