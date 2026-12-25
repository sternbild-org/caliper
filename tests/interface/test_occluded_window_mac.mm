// The frame of a window that macOS does not show, against the real Metal renderer. The test window never comes on the
// screen. It reports the state that the test sets, and its layer counts the requests for a drawable.
#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>
#import <objc/runtime.h>
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#include <imgui.h>

#include "../support/glfw_background.h"
#include "runtime/renderer/host_renderer.h"

#include <cstdio>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
bool shown = true;
int requests = 0;
}  // namespace

@interface TestLayer : CAMetalLayer
@end
@implementation TestLayer
- (id<CAMetalDrawable>)nextDrawable {
    ++requests;
    return [super nextDrawable];
}
@end

namespace {

using caliper_host::HostRenderer;

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

// Draws one frame with a square of the colour and returns the first pixel of its capture.
std::vector<uint8_t> captured(HostRenderer& r, GLFWwindow* window, ImU32 colour) {
    int fw = 0, fh = 0, w = 0, h = 0;
    glfwGetFramebufferSize(window, &fw, &fh);
    require(r.window_capture_request(), "the renderer took no capture request");
    r.new_frame();
    ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2(16, 16), colour);
    r.render(fw, fh);
    std::vector<uint8_t> px;
    auto got = HostRenderer::WindowCapture::Pending;
    while ((got = r.window_capture_poll(&px, &w, &h)) == HostRenderer::WindowCapture::Pending) std::this_thread::yield();
    require(got == HostRenderer::WindowCapture::Ready, "the capture failed");
    require(w == fw && h == fh, "the capture has another size");
    px.resize(3);
    return px;
}

// AppKit registers its observers when it creates the window, thus the test keeps the class of the window and adds the
// two answers to it.
void report_test_state() {
    const Class window = NSClassFromString(@"GLFWWindow");
    require(window != nil, "GLFW names its window class in another way");
    const auto answer = [&](SEL question, id block) {
        const Method inherited = class_getInstanceMethod(window, question);
        require(class_addMethod(window, question, imp_implementationWithBlock(block), method_getTypeEncoding(inherited)),
                "the window class of GLFW answers itself");
    };
    answer(@selector(isVisible), ^BOOL(id) { return YES; });
    answer(@selector(occlusionState), ^NSWindowOcclusionState(id) { return shown ? NSWindowOcclusionStateVisible : 0; });
}

void run() {
    require(caliper_test::glfw_init_in_background(caliper_test::TestWindow::Native), "GLFW did not start");
    auto renderer = caliper_host::make_metal_renderer();
    renderer->window_hints();
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
    GLFWwindow* window = glfwCreateWindow(64, 64, "Occluded Window Test", nullptr, nullptr);
    require(window != nullptr, "the test window did not open");
    NSWindow* native = glfwGetCocoaWindow(window);
    report_test_state();   // the renderer now takes it for a window that the start shows
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    require(renderer->init(window), renderer->start_error().c_str());
    require([native.contentView.layer isMemberOfClass:CAMetalLayer.class], "the window has no Metal layer");
    object_setClass(native.contentView.layer, TestLayer.class);

    const std::vector<uint8_t> red{255, 0, 0}, green{0, 255, 0}, blue{0, 0, 255};
    require(captured(*renderer, window, IM_COL32(255, 0, 0, 255)) == red, "a visible window: another picture");
    require(requests == 1, "a visible window asks for one drawable in a frame");

    shown = false;
    require(captured(*renderer, window, IM_COL32(0, 255, 0, 255)) == green, "an occluded window: not the present frame");
    require(requests == 1, "an occluded window asks for no drawable");
    require(renderer->frame_waits().occluded == 1, "the app does not learn that the window is occluded");

    shown = true;
    require(captured(*renderer, window, IM_COL32(0, 0, 255, 255)) == blue, "visible again: another picture");
    require(requests == 2, "a window that is visible again asks for one drawable in a frame");
    require(renderer->frame_waits().occluded == 0, "the app does not learn that the window is visible");

    renderer->shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
}

}  // namespace

int main() {
    @autoreleasepool {
        try {
            run();
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            return 1;
        }
    }
    return 0;
}
