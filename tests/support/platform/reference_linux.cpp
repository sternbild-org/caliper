#include <fstream>
#include <string>

namespace match_reference {
const std::string& system_build() {
    // The kernel module and the Vulkan driver of NVIDIA always have the same version. Without the module, the file is absent.
    static const std::string build = [] {
        std::string version;
        std::ifstream("/sys/module/nvidia/version") >> version;
        return version;
    }();
    return build;
}
}
