#include "fixtures.h"

namespace api_test {
namespace fs = std::filesystem;
fs::path app_executable(const char* exe) {
    // GLFW changes the working directory when the executable starts in a bundle.
    return fs::path(exe).parent_path() / "Caliper.app" / "Contents" / "MacOS" / "caliper";
}
}
