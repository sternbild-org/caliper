// Create the window and bind its input callbacks.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#include "app/application/window_title.h"
#include "core/platform/mouse_latency.h"
#include <GLFW/glfw3.h>
#include <string>
#include <utility>
#include <vector>
#if defined(__APPLE__)
#include <imgui.h>
#endif

// Creates the GLFW window with the renderer's hints and starts the
// renderer on it; false when either fails (window_ says which).
bool CaliperApp::create_window_and_init(int ww, int wh) {
    glfwDefaultWindowHints();
    renderer_->window_hints();
    if (hidden_) {
        // Never shown, never focused (GLFW shows and focuses a window at
        // creation only when it is visible).
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
        glfwWindowHint(GLFW_FOCUS_ON_SHOW, GLFW_FALSE);
    }
    window_ = glfwCreateWindow(ww, wh, app_window_title().c_str(), nullptr, nullptr);
    if (!window_) return false;
    // Files dropped on the window (the Finder, a file manager) are
    // imported into the workspace by the blueprint page's builder.
    glfwSetWindowUserPointer(window_, this);
    glfwSetDropCallback(window_, [](GLFWwindow* w, int count, const char** paths) {
        auto* app = static_cast<CaliperApp*>(glfwGetWindowUserPointer(w));
        if (!app || count <= 0) return;
        std::vector<std::string> list;
        for (int i = 0; i < count && i < 256; ++i)
            if (paths[i] && *paths[i]) list.emplace_back(paths[i]);
        app->on_drop(std::move(list));
    });
    // The close button and ⌘Q: "Save changes to <name>?" first when the
    // open blueprint has unsaved changes (on_close_request).
    glfwSetWindowCloseCallback(window_, [](GLFWwindow* w) {
        if (auto* app = static_cast<CaliperApp*>(glfwGetWindowUserPointer(w))) app->on_close_request();
    });
    // A press at the pointer's place, on macOS only: GLFW's macOS backend gives a mouse press without the
    // place of its event (cocoa_window.m, mouseDown:), and the window gets no cursor moves
    // while it is not the key window or while moves do not reach it, so ImGui would put the
    // press at the last place it was given, often hundreds of points away, and the drag's
    // first move would then carry that whole distance in one frame. The pointer's place goes
    // to ImGui first: ImGui's GLFW backend (installed by the renderer below) calls the
    // callback it finds here before it adds the button.
#ifdef __APPLE__
    glfwSetMouseButtonCallback(window_, [](GLFWwindow* w, int, int action, int) {
        auto* app = static_cast<CaliperApp*>(glfwGetWindowUserPointer(w));
        if (action != GLFW_PRESS || !app || !ImGui::GetCurrentContext()) return;
        double x = 0.0, y = 0.0;
        if (app->press_at_valid_) {
            x = app->press_at_[0];
            y = app->press_at_[1];
        } else {
            glfwGetCursorPos(w, &x, &y);
        }
        ImGui::GetIO().AddMousePosEvent(float(x), float(y));
    });
#endif
    if (!renderer_->init(window_)) return false;
    caliper_host::mouse_latency_start(window_);
    return true;
}
