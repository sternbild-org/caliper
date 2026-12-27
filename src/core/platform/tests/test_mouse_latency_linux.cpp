// The GLFW null platform keeps the window in memory. The test calls the
// installed callbacks on the main thread and owns the context and trace file.
#include "core/platform/mouse_latency.h"
#include "protocol/env_gen.h"
#include "support/scoped_env.h"
#include "support/test_temp.h"

#include <GLFW/glfw3.h>
#include <backends/imgui_impl_glfw.h>
#include <doctest/doctest.h>
#include <imgui_internal.h>

#include <algorithm>
#include <fstream>
#include <sstream>

using namespace caliper_host;

namespace {

struct Input {
    const std::filesystem::path path = caliper_test::unique_temp_path("mouse-log");
    caliper_test::ScopedEnv log{caliper_env::kMouseLog, nullptr};
    GLFWwindow* window = nullptr;

    ~Input() {
        mouse_latency_stop();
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

// Each setter returns the installed callback. Leave it in place for stop.
template<class Setter>
auto installed(GLFWwindow* window, Setter setter) {
    auto callback = setter(window, nullptr);
    setter(window, callback);
    return callback;
}

} // namespace

TEST_CASE("mouse log links the first camera change to the consumed press and motion") {
    Input input;
    glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_NULL);
    REQUIRE(glfwInit());
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    auto* window = input.window = glfwCreateWindow(100, 100, "Input", nullptr, nullptr);
    REQUIRE(window);
    ImGuiContext* context = ImGui::CreateContext();
    auto& io = context->IO;
    io.IniFilename = io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(100, 100);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    REQUIRE(ImGui_ImplGlfw_InitForOther(window, true));
    mouse_latency_start(window);
    CHECK_FALSE(mouse_latency_enabled());
    input.log.set(input.path.c_str());
    mouse_latency_start(window);
    REQUIRE(mouse_latency_enabled());
    auto button = installed(window, glfwSetMouseButtonCallback);
    auto move = installed(window, glfwSetCursorPosCallback);
    auto scroll = installed(window, glfwSetScrollCallback);

    // An unrelated position already in the queue must not acquire the press ID.
    io.AddMousePosEvent(10, 10);
    button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
    ImGui::NewFrame();
    REQUIRE(io.MouseDown[0]);
    const unsigned press = context->InputEventsTrail.back().EventId;
    mouse_latency_camera(0);
    ImGui::EndFrame();

    move(window, 30.25, 40);
    move(window, 10, 10);
    ImGui::NewFrame();
    REQUIRE(context->InputEventsTrail.Size == 2);
    const unsigned first = context->InputEventsTrail.front().EventId;
    const unsigned last = context->InputEventsTrail.back().EventId;
    mouse_latency_consume();
    mouse_latency_camera(0);
    mouse_latency_camera(0);
    ImGui::EndFrame();

    scroll(window, 0, 1);
    ImGui::NewFrame();
    REQUIRE(io.MouseWheel == 1);
    const unsigned wheel = context->InputEventsTrail.back().EventId;
    ImGui::EndFrame();
    mouse_latency_stop();
    CHECK_FALSE(mouse_latency_enabled());
    CHECK(installed(window, glfwSetMouseButtonCallback) == ImGui_ImplGlfw_MouseButtonCallback);
    CHECK(installed(window, glfwSetCursorPosCallback) == ImGui_ImplGlfw_CursorPosCallback);
    CHECK(installed(window, glfwSetScrollCallback) == ImGui_ImplGlfw_ScrollCallback);

    std::ifstream file(input.path);
    std::string line;
    while (std::getline(file, line) && line.starts_with('#')) {}
    REQUIRE(line == "stage\tsequence\tevent_id\tns_type\timgui_type\tbutton\tevent_s\tcallback_s\tconsume_lo_s\tconsume_s\tcamera_s\tframe\tx\ty");
    auto row = [&](const char* stage, unsigned sequence, unsigned event, int type) {
        REQUIRE(std::getline(file, line));
        CAPTURE(line);
        REQUIRE(std::count(line.begin(), line.end(), '\t') == 13);
        std::istringstream fields(line);
        std::string name, x, y;
        unsigned seq, id;
        int native, kind, b, frame;
        double time, callback, start, end, camera;
        REQUIRE(bool(fields >> name >> seq >> id >> native >> kind >> b >> time >> callback
                            >> start >> end >> camera >> frame >> x >> y));
        CHECK(name == stage);
        CHECK(seq == sequence);
        CHECK(id == event);
        CHECK(kind == type);
        CHECK(b == (sequence == 1 ? GLFW_MOUSE_BUTTON_LEFT : -1));
        CHECK(native == 0);
        CHECK(time == -1);
        CHECK(callback >= 0);
        if (event) {
            CHECK(start >= callback);
            CHECK(end >= start);
        }
        if (name.starts_with("camera_")) CHECK(camera >= end);
        if (sequence == 2) {
            CHECK(std::stod(x) == 30.25);
            CHECK(std::stod(y) == 40);
        }
    };
    row("callback", 1, 0, 0);
    row("consume", 1, press, ImGuiInputEventType_MouseButton);
    row("callback", 2, 0, 0);
    row("callback", 3, 0, 0);
    row("consume", 2, first, ImGuiInputEventType_MousePos);
    row("consume", 3, last, ImGuiInputEventType_MousePos);
    row("camera_press", 1, press, ImGuiInputEventType_MouseButton);
    row("camera_first_motion", 2, first, ImGuiInputEventType_MousePos);
    row("camera_motion", 3, last, ImGuiInputEventType_MousePos);
    row("callback", 4, 0, 0);
    row("consume", 4, wheel, ImGuiInputEventType_MouseWheel);
    CHECK_FALSE(std::getline(file, line));
}
