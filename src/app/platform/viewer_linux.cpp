// GLFW owns the window and input on the main thread. The app renderer owns
// the surface and GPU work. Release the borrowed core before either one.
#include "app/platform/viewer.h"
#include "protocol/base/app_paths.h"
#include "runtime/embed/core_lifecycle.h"
#include "runtime/embed/embed_core.h"
#include "runtime/embed/render_stats.h"
#include "runtime/instrument_host/host_services.h"
#include "runtime/renderer/host_renderer.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <unistd.h>
#include <cstdio>
#include <fstream>

namespace caliper_viewer {
void configure_stats() {}

void rss_mb(double* rss, double* footprint) {
    // statm counts resident pages. Linux has no Mach footprint counter.
    *rss = *footprint = -1;
    const long page = sysconf(_SC_PAGESIZE);
    unsigned long size, resident;
    if (std::ifstream("/proc/self/statm") >> size >> resident && page > 0)
        *rss = static_cast<double>(resident) * page / (1024 * 1024);
}

void offscreen_frame() {
    caliper_core_live_poll(g_core);
    caliper_core_frame(g_core);
    dump_views();
}

static int show_session(GLFWwindow* window, caliper_host::HostRenderer& renderer) {
    caliper_core_live_picker(g_core, 1, g_opt.data_root.c_str());
    if ((!g_opt.session.empty() || !g_opt.url.empty()) && !attach_requested()) {
        std::fprintf(stderr, "[caliper-viewer] %s\n", caliper_core_last_error(g_core));
        return 2;
    }
    caliper_core_live_poll(g_core);
    if (caliper::app_data_guard_reason().empty()) glfwShowWindow(window);
    std::fprintf(stderr, "[caliper-viewer] ready pid=%d renderer=%s session=%s\n",
                 getpid(), renderer.name(), g_opt.url.empty() ? g_opt.session.c_str() : url_display(g_opt.url).c_str());
    std::string title;
    run_frames([&] {
        if (glfwWindowShouldClose(window)) return false;
        caliper_core_live_poll(g_core);
        renderer.new_frame_with_input(glfwPollEvents);
        const auto& io = ImGui::GetIO();
        caliper_core_hosted_frame(g_core, 0, 0, io.DisplaySize.x, io.DisplaySize.y, io.DisplayFramebufferScale.x);
        int width, height;
        glfwGetFramebufferSize(window, &width, &height);
        renderer.render(width, height);
        caliper_stats::end_frame(g_core);
        dump_views();
        const auto next = window_title();
        if (title != next) {
            title = next;
            glfwSetWindowTitle(window, title.c_str());
        }
        return true;
    });
    return 0;
}

int run_window() {
    install_stop_signals();
    std::string why;
    auto renderer = caliper_host::core_select_renderer(&why);
    if (!renderer) {
        std::fprintf(stderr, "[caliper-viewer] %s\n", why.c_str());
        return 3;
    }
    glfwSetErrorCallback([](int, const char* error) { viewer_log(nullptr, 3, error); });
    if (!glfwInit()) return 3;
    caliper_host::core_create_ui_context();
    ImGui::GetIO().IniFilename = nullptr;
    renderer->window_hints();
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    auto* window = glfwCreateWindow(g_opt.width, g_opt.height, "", nullptr, nullptr);
    int rc = 3;
    if (window && renderer->init(window)) {
        g_core = caliper_core_create_hosted(renderer.get(), true);
        if (g_core) {
            g_core->log_fn = viewer_log;
            caliper_host::services_set_renderer(renderer.get());
            rc = show_session(window, *renderer);
            caliper_core_destroy_hosted(g_core);
            g_core = nullptr;
            caliper_host::services_set_renderer(nullptr);
        }
        renderer->shutdown();
    } else if (window) {
        viewer_log(nullptr, 3, renderer->start_error().c_str());
    }
    renderer.reset();
    caliper_host::core_destroy_ui_context();
    if (window) glfwDestroyWindow(window);
    glfwTerminate();
    return rc;
}
}  // namespace caliper_viewer
