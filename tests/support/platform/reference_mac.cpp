#include <string>
#include <sys/sysctl.h>

namespace match_reference {
const std::string& system_build() {
    static const std::string build = [] {
        char value[256] = {};
        std::size_t size = sizeof value;
        if (sysctlbyname("kern.osversion", value, &size, nullptr, 0) == 0 && size > 0 && size <= sizeof value)
            return std::string(value, size - 1);
        return std::string();
    }();
    return build;
}
}
