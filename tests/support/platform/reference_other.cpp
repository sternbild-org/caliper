#include <string>

namespace match_reference {
const std::string& os_build() {
    // The saved Metal references alone carry the kernel build number.
    static const std::string unavailable;
    return unavailable;
}
}
