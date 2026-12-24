#include "sending_support.h"

bool network_viewer_starts_training() { return true; }

TEST_CASE("libcaliper_cpp.dylib links no GPU, window, or LibTorch frameworks") {
    const std::string cmd = std::string("otool -L \"") + CALIPER_CPP_LIB_PATH + "\"";
    FILE* pipe = popen(cmd.c_str(), "r");
    REQUIRE(pipe != nullptr);
    std::string out;
    char buf[512];
    while (fgets(buf, sizeof(buf), pipe)) out += buf;
    const int rc = pclose(pipe);
    REQUIRE(rc == 0);
    INFO("otool -L output:\n" << out);

    CHECK(out.find("Metal") == std::string::npos);
    CHECK(out.find("Foundation") == std::string::npos);
    CHECK(out.find("Cocoa") == std::string::npos);
    CHECK(out.find("AppKit") == std::string::npos);
    CHECK(out.find("QuartzCore") == std::string::npos);
    CHECK(out.find("glfw") == std::string::npos);
    CHECK(out.find("GLFW") == std::string::npos);
    CHECK(out.find("Vulkan") == std::string::npos);
    CHECK(out.find("libtorch") == std::string::npos);
    CHECK(out.find("libcaliper_producer") == std::string::npos);
}
