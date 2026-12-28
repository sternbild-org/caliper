#pragma once
// One frame of a live page as the app draws it: the run bar on top and the views below it.
#include "gpu_skip.h"

#include "runtime/embed/core_lifecycle.h"
#include "runtime/instrument_host/host_services.h"
#include "runtime/live/live_attach.h"
#include "runtime/live/live_controls.h"
#include "runtime/live/live_ui_driver.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <memory>

namespace live_net_test {

struct HostFrame {
    std::unique_ptr<caliper_host::HostRenderer> renderer;
    bool ok = false;
    HostFrame() {
        caliper_host::core_create_ui_context();
        renderer = caliper_host::make_metal_renderer();
        ok = !caliper_test::force_no_gpu() && renderer &&
             renderer->canvas_init(nullptr, caliper_host::HostRenderer::CANVAS_OFFSCREEN, 1000, 480);
        caliper_host::services_set_renderer(renderer.get());
    }
    ~HostFrame() {
        caliper_host::services_set_renderer(nullptr);
        if (renderer) renderer->canvas_shutdown();
        renderer.reset();
        caliper_host::core_destroy_ui_context();
    }
    // One frame of a live page: the run bar on top, the views below, the
    // shared selection over them. The driver's input goes in first.
    void frame(caliper_live::Attachment& a, caliper_live::UiDriver* driver) {
        a.poll();
        if (driver) driver->feed();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        io.DisplaySize = ImVec2(1000.0f, 480.0f);
        io.DeltaTime = 1.0f / 60.0f;
        renderer->canvas_new_frame();
        const caliper_live::ControlsLook look;
        if (caliper_live::RunControls* rc = a.controls()) {
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(1000, 40));
            ImGui::Begin("##bar", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
            caliper_live::draw_run_bar(*rc, look, 980.0f);
            ImGui::End();
        }
        a.draw(0.0f, 44.0f, 1000.0f, 436.0f, 1.0f);
        renderer->canvas_render();
        if (driver) driver->finish_draw(a.core(), a.controls(), "live", {});
    }
};

}  // namespace live_net_test
