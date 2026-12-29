#include <string>

namespace match_reference {
const std::string& system_build() {
    // No saved image belongs to an environment of this system.
    static const std::string unavailable;
    return unavailable;
}
}
