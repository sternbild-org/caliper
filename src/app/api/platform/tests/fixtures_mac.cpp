#include "fixtures.h"

namespace api_test {
namespace fs = std::filesystem;
fs::path app_executable(const char* exe) {
    // GLFW changes the working directory when the executable starts in a bundle.
    return fs::path(exe).parent_path() / "Caliper.app" / "Contents" / "MacOS" / "caliper";
}

Rebuild rebuild_fixture() {
    return [](const fs::path& build, const fs::path& fixtures) {
        // Replace the library atomically so the next launch sees a complete file.
        const auto replacement = fixtures / "replacement.dylib";
        fs::copy_file(build / "test-rebuilt/libthrowing.dylib", replacement);
        fs::rename(replacement, fixtures / "libthrowing.dylib");
    };
}
}
