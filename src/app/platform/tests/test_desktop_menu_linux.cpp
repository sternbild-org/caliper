// Drive the visible menu in a private ImGui context. The page consumes
// the same input events as the application without a window or renderer.
#include "app/platform/desktop_menu.h"
#include "app/platform/desktop_menu_items.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <optional>
#include <string>

namespace {
using Menu = caliper_host::DesktopMenu;
using Action = Menu::Action;

struct Page {
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGuiContext* ui = ImGui::CreateContext();
    std::optional<Menu> menu;
    std::string panel = "loss";
    std::string selection = "curve";
    std::optional<Action> picked;
    char text[32]{};
    ImGuiID field = 0;
    bool show_field = true;
    bool panel_undo = false;
    bool find = false;
    bool settings = false;
    std::string command;

    Page() {
        ImGui::SetCurrentContext(ui);
        ui->IO.IniFilename = nullptr;
        ui->IO.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        ui->IO.DisplaySize = {640, 480};
        menu.emplace(nullptr, [this](Action) { return ui->OpenPopupStack.empty(); });
        menu->target = [this] { return Menu::Target{panel, selection}; };
        menu->unbound = [this](Action action) { picked = action; };
        draw();
    }

    ~Page() {
        menu.reset();
        ImGui::DestroyContext(ui);
        ImGui::SetCurrentContext(previous);
    }

    void draw() {
        menu->dispatch();
        ImGui::NewFrame();
        ImGui::Begin("Panel");
        if (show_field) {
            field = ImGui::GetID("Value");
            ImGui::InputText("Value", text, sizeof(text));
        }
        if (!ui->IO.WantTextInput && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) panel_undo = true;
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_F)) find = true;
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Comma)) settings = true;
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_K)) command = panel;
        ImGui::End();
        ImGui::Render();
    }

    void open(const char* group) {
        auto* bar = ImGui::FindWindowByName("##MainMenuBar");
        REQUIRE(bar);
        // BeginMenuBar adds a scope to the bar window.
        ImGui::ActivateItemByID(ImHashStr(group, 0, bar->GetID("##MenuBar")));
        draw();
        REQUIRE_FALSE(ui->OpenPopupStack.empty());
    }

    void select(Action action) {
        auto* popup = ui->OpenPopupStack.back().Window;
        REQUIRE(popup);
        ImGui::ActivateItemByID(popup->GetID(caliper_host::desktop_menu::find(action)->title));
        draw();
        REQUIRE(ui->OpenPopupStack.empty());
    }

    void edit() {
        ImGui::ActivateItemByID(field);
        draw();
        ui->IO.AddInputCharactersUTF8("x");
        draw();
        REQUIRE(std::string(text) == "x");
    }
};

TEST_CASE("a saved frame uses the full page area") {
    Page page;
    auto* viewport = static_cast<ImGuiViewportP*>(ImGui::GetMainViewport());
    REQUIRE(viewport->BuildWorkInsetMin.y > 0);
    page.menu->capturing = true;
    page.draw();
    CHECK(viewport->BuildWorkInsetMin.y == 0);
    CHECK_FALSE(ImGui::FindWindowByName("##MainMenuBar")->Active);
}

#if CALIPER_WITH_BUILDER
TEST_CASE("File keeps the application Settings action") {
    Page page;
    page.open("File");
    page.select(Action::settings);
    page.draw();
    CHECK(page.settings);
}
#endif

TEST_CASE("File opens a project without a function key") {
    Page page;
    page.open("File");
    page.select(Action::open_project);
    page.draw();
    CHECK(page.picked == Action::open_project);
    CHECK_FALSE(ImGui::IsKeyPressed(ImGuiKey_F2));
}

TEST_CASE("Edit sends Find to the page") {
    Page page;
    page.open("Edit");
    page.select(Action::find);
    page.draw();
    CHECK(page.find);
}

TEST_CASE("View sends Command to the panel that held focus") {
    Page page;
    page.open("View");
    page.select(Action::command);
    page.draw();
    CHECK(page.command == "loss");
}

TEST_CASE("Edit undoes text without a panel undo") {
    Page page;
    page.edit();
    page.open("Edit");
    page.select(Action::undo);
    page.draw();
    REQUIRE(ImGui::GetActiveID() == page.field);
    page.draw();
    page.draw();
    CHECK(std::string(page.text).empty());
    CHECK_FALSE(page.panel_undo);
}

TEST_CASE("a pending command needs the same panel and selection") {
    Page page;
    page.open("View");
    page.select(Action::command);
    SUBCASE("a different panel") { page.panel = "accuracy"; }
    SUBCASE("a deleted selection") { page.selection.clear(); }
    page.draw();
    CHECK(page.command.empty());
}

TEST_CASE("a field that disappears cannot pass its undo to the panel") {
    Page page;
    page.edit();
    page.open("Edit");
    page.select(Action::undo);
    SUBCASE("before restoration") { page.show_field = false; }
    SUBCASE("after restoration") { page.draw(); page.show_field = false; }
    page.draw();
    page.draw();
    page.draw();
    CHECK_FALSE(page.panel_undo);
    CHECK_FALSE(ImGui::IsKeyPressed(ImGuiKey_Z));
}
}  // namespace
