// The Metal window capture of caliper_export_tests, and the PNG writer on a full disk. The test
// thread owns the hidden window, its renderer and the binding of that renderer to the service
// registry. A missing device reports a GPU skip. The case of the PNG writer uses no device.
#include "interface/export_fixture.h"
#import <Metal/Metal.h>
#include <GLFW/glfw3.h>
#include <imgui.h>
#include "support/glfw_background.h"
#include "support/platform/test_proc_posix.h"

namespace {

// Stands up a real Metal renderer and BINDS it to the process service registry
// (services_set_renderer), as the app does. One per process (the registry is
// process-wide).
struct MetalHostEnv {
    bool ok = false;
    bool glfw_ok = false;
    GLFWwindow* window = nullptr;
    ImGuiContext* imgui_ctx = nullptr;
    std::unique_ptr<HostRenderer> renderer;
    id<MTLDevice> device = nil;

    MetalHostEnv() {
        glfw_ok = !caliper_test::force_no_gpu() && caliper_test::glfw_init_in_background();
        if (!glfw_ok) return;
        device = MTLCreateSystemDefaultDevice();
        if (device == nil) return;
        renderer = make_metal_renderer();
        glfwDefaultWindowHints();
        renderer->window_hints();
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        window = glfwCreateWindow(64, 64, "caliper_export_tests", nullptr, nullptr);
        if (!window) return;
        imgui_ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(imgui_ctx);
        if (!renderer->init(window)) return;
        services_set_renderer(renderer.get());
        ok = true;
    }
    ~MetalHostEnv() {
        if (renderer) services_set_renderer(nullptr);   // drop bridge ref first
        if (ok) renderer->shutdown();
        if (imgui_ctx) { ImGui::SetCurrentContext(imgui_ctx); ImGui::DestroyContext(imgui_ctx); }
        if (window) glfwDestroyWindow(window);
        if (glfw_ok) glfwTerminate();
    }
};
MetalHostEnv& env() { static MetalHostEnv e; return e; }

}  // namespace

TEST_CASE("png writer: a write that fails at the close keeps the previous file") {
    const std::string png = tmp_path("late.png");
    const std::vector<uint8_t> before(3 * 2 * 4, 0x40), after(3 * 2 * 4, 0xC0);
    REQUIRE(export_write_png_atomic(png, before.data(), 3, 2));
    const auto previous = read_file(png);
    REQUIRE(previous.size() > 40);
    std::string why;
    bool written = true;
    {
        const caliper_test::FileSizeLimit limit(40);
        written = export_write_png_atomic(png, after.data(), 3, 2, &why);
    }
    CHECK_FALSE(written);
    CHECK(why == "cannot write the PNG " + png + ".caliper_tmp");
    CHECK(read_file(png) == previous);
    CHECK_FALSE(fs::exists(png + ".caliper_tmp"));
    // The next call writes all the bytes.
    REQUIRE(export_write_png_atomic(png, after.data(), 3, 2));
    CHECK(read_file(png) != previous);
}

// The hidden window gives the test process no Dock icon or menu bar: it is a window
// of the null platform of GLFW, which starts no AppKit application
// (support/glfw_background.h).
TEST_CASE("metal live: the test process has no Dock icon or menu bar") {
    if (!env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    CHECK(glfwGetPlatform() == GLFW_PLATFORM_NULL);
}

// Caliper API's capture in the app's window (api/window_captures.h): the
// Metal window path copies the frame it draws, with no extra render. The window
// is the hidden one of this binary (support/glfw_background.h), so the renderer
// draws the frame in its own texture and presents nothing.
TEST_CASE("metal live: the window's frame is read back for a capture (window path)") {
    if (!env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    HostRenderer& r = *env().renderer;
    REQUIRE(r.window_capture_supported());
    int fw = 0, fh = 0;
    glfwGetFramebufferSize(env().window, &fw, &fh);
    REQUIRE(fw > 0);
    REQUIRE(r.window_capture_request());
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    HostRenderer::WindowCapture got = r.window_capture_poll(&px, &w, &h);
    CHECK(got == HostRenderer::WindowCapture::Armed);
    r.new_frame();
    // Only this frame contains the red square. The capture must complete without a second draw.
    ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2(16, 16), IM_COL32(255, 0, 0, 255));
    r.render(fw, fh);
    while ((got = r.window_capture_poll(&px, &w, &h)) == HostRenderer::WindowCapture::Pending)
        std::this_thread::yield();
    REQUIRE(got == HostRenderer::WindowCapture::Ready);
    CHECK(w == fw);
    CHECK(h == fh);
    REQUIRE(px.size() == (size_t)w * (size_t)h * 4);
    auto at = [&](int x, int y) { return px.data() + ((size_t)y * (size_t)w + (size_t)x) * 4; };
    // Top row first, RGBA, opaque: red at the top left, and the clear colour
    // (0.05, 0.05, 0.08, 1.0) quantized to BGRA8Unorm at the bottom right
    // (round(0.05 * 255) = 13, round(0.08 * 255) = 20, within +/-1 unorm8 level).
    CHECK(at(1, 1)[0] == 255);
    CHECK(at(1, 1)[1] == 0);
    CHECK(at(1, 1)[2] == 0);
    CHECK(std::abs(int(at(w - 2, h - 2)[0]) - 13) <= 1);
    CHECK(std::abs(int(at(w - 2, h - 2)[1]) - 13) <= 1);
    CHECK(std::abs(int(at(w - 2, h - 2)[2]) - 20) <= 1);
    CHECK(at(w - 2, h - 2)[3] == 255);
    std::unordered_set<uint32_t> colours;
    for (size_t i = 0; i < (size_t)w * (size_t)h; ++i) {
        uint32_t c;
        std::memcpy(&c, px.data() + 4 * i, 4);
        colours.insert(c);
    }
    CHECK(colours.size() > 1);
    // Nothing armed: the next poll reports none, and frames go on.
    CHECK(r.window_capture_poll(&px, &w, &h) == HostRenderer::WindowCapture::None);
    r.new_frame();
    r.render(fw, fh);
}
