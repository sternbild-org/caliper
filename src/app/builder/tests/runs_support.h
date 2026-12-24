#pragma once
// Tests of the runs panel (runs_pane.h, design/hosted-runs.md): the fields,
// the card text, the id it suggests, the workspace's scripts, the layout at
// two window sizes, and the panel's clicks over a real session, whose
// run.start, run.fork and run.stop reach a fake model runner with the origin
// ui; then, with a Python that imports Caliper LIB, the same clicks over the
// app's model runner and the stand-in run, from the start to the stop of a
// run and its fork, with no child left. Every wait waits on the runner's
// state, never on a fixed sleep, and every child ends by its process id, also
// when a check fails.
#include "runtime/interface_engine/luau_checks.h"
#include "app/builder/runs_pane.h"
#include "app/builder/demo_open.h"
#include "runtime/loading/load_progress.h"
#include <core/source_gate.h>
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/catalog_providers/metrics_catalog.h"
#include "core/runner/model_runner.h"
#include "app/builder/tests/runs_pane_fake_runner.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <core/session/session.h>

#include <doctest/doctest.h>

#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace cb = caliper_builder;
namespace fs = std::filesystem;
using caliper_host::RunsPanel;
using nlohmann::json;
using runs_panel_test::FakeRunner;

namespace {

std::string fresh_dir(const std::string& name) {
    const fs::path p = fs::path(CALIPER_RUNS_PANEL_TEST_TMP) / name;
    std::error_code ec;
    fs::remove_all(p, ec);
    fs::create_directories(p);
    return fs::canonical(p).u8string();
}

void write_text(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

std::unique_ptr<cb::Session> open_session(const std::string& ws) {
    cb::Session::Open o = cb::Session::open(caliper_ui::luau_checks(), ws);
    REQUIRE_MESSAGE(!o.error, o.error.message);
    return std::move(o.session);
}

// One frame of the app: the session's queue runs what waits, then the panel
// reads the answer, as AppSession::frame() and the panel's frame() do.
void tick(cb::Session& s, RunsPanel& panel, cb::ModelRunner* runner) {
    s.queue().drain();
    panel.frame(&s, runner);
}

// Six pixels a character, as a monospace face would measure.
float measure(const std::string& t) { return 6.0f * static_cast<float>(t.size()); }

struct HeadlessUi {
    ImGuiContext* context = ImGui::CreateContext();

    HeadlessUi() {
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(900, 420);
        io.DeltaTime = 1.0f / 60.0f;
    }

    ~HeadlessUi() { ImGui::DestroyContext(context); }

    void frame(const std::function<void()>& draw) {
        ImGui::NewFrame();
        draw();
        ImGui::Render();
        for (ImTextureData* tex : ImGui::GetPlatformIO().Textures) {
            if (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates) {
                tex->SetTexID((ImTextureID)(intptr_t)1);
                tex->SetStatus(ImTextureStatus_OK);
            } else if (tex->Status == ImTextureStatus_WantDestroy) {
                tex->SetTexID(ImTextureID_Invalid);
                tex->SetStatus(ImTextureStatus_Destroyed);
            }
        }
    }
};

}  // namespace
