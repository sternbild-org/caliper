// The shared bars of a window: what each draws for its input, and the one request that a press gives.

#include <doctest/doctest.h>

#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/ui/window_bars.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <string>
#include <vector>

namespace {

using namespace caliper_ui;

struct BarsUi {
    ImGuiContext* prev = ImGui::GetCurrentContext();
    ImGuiContext* ctx = ImGui::CreateContext();
    BarItems items;

    BarsUi() {
        ImGui::SetCurrentContext(ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = io.LogFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = {1280.0f, 800.0f};
        io.DeltaTime = 1.0f / 60.0f;
        REQUIRE(sternbild::load_fonts(sternbild::default_font_paths()));
        sternbild::apply_style();
    }
    ~BarsUi() {
        for (ImTextureData* tex : ImGui::GetPlatformIO().Textures) {
            tex->SetTexID(ImTextureID_Invalid);
            tex->SetStatus(ImTextureStatus_Destroyed);
        }
        sternbild::load_fonts_from_memory(nullptr, 0, nullptr, 0);
        ImGui::DestroyContext(ctx);
        ImGui::SetCurrentContext(prev);
    }
    // One frame of a bar. `press` names the control that a press gets.
    template <class Draw>
    auto frame(Draw draw, const std::string& press = {}) {
        items.clear();
        ControlPress control;
        if (!press.empty()) control.offer(press);
        ImGui::NewFrame();
        auto request = draw();
        ImGui::Render();
        for (ImTextureData* tex : ImGui::GetPlatformIO().Textures)
            if (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates) {
                tex->SetTexID(1);
                tex->SetStatus(ImTextureStatus_OK);
            }
        if (!press.empty()) taken = control.finish();
        return request;
    }
    bool drawn(const std::string& name) const { return items.count(name) != 0; }
    bool taken = false;   // a control took the last press
};

WindowTab tab(std::string id, std::string name) {
    WindowTab out;
    out.id = std::move(id);
    out.name = std::move(name);
    return out;
}

}  // namespace

TEST_CASE("tab row: a press gives the tab to open and the row keeps the current tab") {
    BarsUi ui;
    TabRow row;
    std::vector<WindowTab> tabs = {tab("a", "Class Separation"), tab("b", "Digit Occlusion"), tab("c", "Broken")};
    tabs[2].available = false;
    tabs[2].refusal = "It does not load.";
    std::string current = "a";
    bool busy = false;
    const auto draw = [&](const std::string& press = {}) {
        return ui.frame([&] { return row.draw({tabs, current, busy}, ui.items); }, press);
    };
    do draw(); while (row.layout_pending());   // ImGui lays out a new tab after its first draw
    CHECK(ui.drawn("selected-tab:a"));
    CHECK(ui.items.at("tab:a").Max.x <= ui.items.at("tab:b").Min.x);
    CHECK(ui.items.at("tab:b").Max.x <= ui.items.at("tab:c").Min.x);

    CHECK(draw("tab:b").open == "b");
    CHECK(draw().open.empty());
    CHECK(ui.drawn("selected-tab:a"));   // the caller did not change the instrument
    CHECK(draw("tab:c").open.empty());
    CHECK_FALSE(ui.taken);
    busy = true;
    CHECK(draw("tab:b").open.empty());
    CHECK_FALSE(ui.taken);
    busy = false;
    current = "b";
    draw();
    CHECK(ui.drawn("selected-tab:b"));
    CHECK(draw("tab:b").open.empty());   // the tab that shows
    tabs.clear();
    draw();
    CHECK(ui.items.empty());
}

TEST_CASE("tab row: a window draws only the actions that it has") {
    BarsUi ui;
    TabRow row;
    std::vector<WindowTab> tabs = {tab("a", "Class Separation"), tab("b", "Digit Occlusion")};
    tabs[0].original = tabs[0].read_only = true;
    const std::string current = "a";
    bool file_actions = false, make = false;
    const auto draw = [&](const std::string& press = {}) {
        return ui.frame([&] { return row.draw({tabs, current, false, file_actions, make}, ui.items); }, press);
    };
    do draw(); while (row.layout_pending());
    CHECK_FALSE(ui.drawn("tab:new"));
    draw("tab-actions:b");
    CHECK_FALSE(ui.taken);

    file_actions = make = true;
    draw();
    CHECK(ui.drawn("tab:new"));
    CHECK(draw("tab:new").new_instrument);
    draw("tab-actions:b");
    CHECK(ui.taken);
    draw();
    for (const char* item : {"tab-menu:open-copy", "tab-menu:duplicate", "tab-menu:rename", "tab-menu:remove"})
        CHECK_MESSAGE(ui.drawn(item), item);
    const auto request = draw("tab-menu:duplicate");
    CHECK(request.action == TabAction::duplicate);
    CHECK(request.action_id == "b");
    CHECK(request.open.empty());
    draw();
    draw("tab-actions:a");
    draw();
    CHECK(ui.drawn("tab-menu:duplicate"));
    CHECK_FALSE(ui.drawn("tab-menu:rename"));   // a bundled original
    CHECK_FALSE(ui.drawn("tab-menu:remove"));
}

TEST_CASE("tab row: a tab shows its marks and has room for them") {
    BarsUi ui;
    TabRow row;
    std::vector<WindowTab> tabs = {tab("a", "Class Separation"), tab("b", "Digit Occlusion")};
    const std::string current = "a";
    const auto draw = [&] { return row.draw({tabs, current}, ui.items); };
    const auto width = [&](const char* id) {
        ui.frame(draw);   // ImGui measures the name here and lays it out in the next draw
        do ui.frame(draw); while (row.layout_pending());
        return ui.items.at(std::string("tab:") + id).GetWidth();
    };
    const float plain = width("b");
    CHECK(row.marks("a").empty());
    tabs[0].original = tabs[0].unsaved = true;
    tabs[1].unread = true;
    const float unread = width("b");
    CHECK(unread > plain);
    CHECK(row.marks("a") == "Original \xc2\xb7 unsaved");
    CHECK(row.marks("b").empty());
    tabs[1].loss = "3 snapshots lost on Stroke Grid (step 142)";
    CHECK(width("b") > unread);
    // The current tab shows no dot, because its data is on the page.
    tabs[1] = tab("b", "Digit Occlusion");
    tabs[0].unread = false;
    const float shown = width("a");
    tabs[0].unread = true;
    CHECK(width("a") == shown);
}
