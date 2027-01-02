// Exercise the recorder and the ImGui event queue without a display server.
#include "core/platform/mouse_latency.h"
#include "protocol/env_gen.h"
#include "support/scoped_env.h"
#include "support/test_temp.h"

#include <GLFW/glfw3.h>
#include <backends/imgui_impl_glfw.h>
#include <doctest/doctest.h>
#include <imgui_internal.h>

#include <fstream>
#include <sstream>
#include <vector>

namespace {

struct MouseInput {
    const std::filesystem::path path = caliper_test::unique_temp_path("mouse-trace");
    caliper_test::ScopedEnv log{caliper_env::kMouseLog, path.c_str()};
    GLFWwindow* window = nullptr;

    ~MouseInput() {
        caliper_host::mouse_latency_stop();
        if (ImGui::GetCurrentContext()) {
            if (ImGui::GetIO().BackendPlatformUserData) ImGui_ImplGlfw_Shutdown();
            ImGui::DestroyContext();
        }
        if (window) glfwDestroyWindow(window);
        glfwTerminate();
        glfwInitHint(GLFW_PLATFORM, GLFW_ANY_PLATFORM);
        std::filesystem::remove(path);
    }
};

template<class Setter>
auto installed(GLFWwindow* window, Setter setter) {
    auto callback = setter(window, nullptr);
    setter(window, callback);
    return callback;
}

} // namespace

TEST_CASE("mouse trace keeps the button position through consumption and the first camera change") {
    using namespace caliper_host;
    MouseInput input;
    glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_NULL);
    REQUIRE(glfwInit());
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    auto* window = input.window = glfwCreateWindow(100, 100, "Mouse", nullptr, nullptr);
    REQUIRE(window);
    ImGuiContext* context = ImGui::CreateContext();
    auto& io = context->IO;
    io.IniFilename = io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(100, 100);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    REQUIRE(ImGui_ImplGlfw_InitForOther(window, true));
    mouse_latency_start(window);
    REQUIRE(mouse_latency_enabled());
    auto button = installed(window, glfwSetMouseButtonCallback);
    auto move = installed(window, glfwSetCursorPosCallback);

    move(window, 11, 12);
    // The null platform moves the cursor without a motion callback.
    glfwSetCursorPos(window, 37, 49);
    button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
    glfwSetCursorPos(window, 71, 82);
    ImGui::NewFrame();
    REQUIRE(io.MouseDown[0]);
    const unsigned press = context->InputEventsTrail.back().EventId;
    ImGui::EndFrame();

    move(window, 50.25, 61);
    move(window, 71, 82);
    ImGui::NewFrame();
    REQUIRE(context->InputEventsTrail.Size == 2);
    const unsigned first = context->InputEventsTrail.front().EventId;
    const unsigned last = context->InputEventsTrail.back().EventId;
    mouse_latency_camera(0);
    mouse_latency_camera(0);
    ImGui::EndFrame();
    mouse_latency_stop();
    CHECK(installed(window, glfwSetMouseButtonCallback) == ImGui_ImplGlfw_MouseButtonCallback);
    CHECK(installed(window, glfwSetCursorPosCallback) == ImGui_ImplGlfw_CursorPosCallback);

    std::ifstream file(input.path);
    std::string line;
    REQUIRE(std::getline(file, line));
    CHECK(line.find("event_s unavailable") != std::string::npos);
    CHECK(line.find("steady_clock") != std::string::npos);
    REQUIRE(std::getline(file, line));
    CHECK(line == "stage\tsequence\tevent_id\timgui_type\tbutton\tcallback_s\tconsume_lo_s\tconsume_s\tcamera_s\tframe\tx\ty\tposition_source");
    std::vector<std::string> records;
    while (std::getline(file, line)) {
        std::istringstream fields(line);
        std::string stage, source;
        unsigned seq, id;
        int kind, b, frame;
        double callback, start, end, camera, x, y;
        REQUIRE(bool(fields >> stage >> seq >> id >> kind >> b >> callback >> start >> end
                            >> camera >> frame >> x >> y >> source));
        if (seq == 2) {
            CHECK(b == GLFW_MOUSE_BUTTON_LEFT);
            CHECK(x == 37);
            CHECK(y == 49);
            CHECK(source == "cursor_query");
            CHECK(id == (stage == "callback" ? 0 : press));
            records.push_back(stage);
        } else if (stage == "camera_first_motion" || stage == "camera_motion") {
            CHECK(source == "motion");
            CHECK(id == (stage == "camera_first_motion" ? first : last));
            CHECK(x == (id == first ? 50.25 : 71));
            CHECK(y == (id == first ? 61 : 82));
            records.push_back(stage);
        }
    }
    const std::vector<std::string> expected{"callback", "consume", "camera_press",
                                            "camera_first_motion", "camera_motion"};
    CHECK(records == expected);
}
