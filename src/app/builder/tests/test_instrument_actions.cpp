// The file dialog keeps a Return key only for the action that received it.
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/instrument_actions.h"
#include "app/builder/save_prompt.h"
#include "app/pages/landing_screen.h"
#include "blueprint_test_workspace.h"
#include "core/commands/command.h"
#include "core/commands/queue.h"
#include "core/session/session.h"
#include "core/workspace/workspace_files.h"
#include "runtime/instrument_host/instrument_manifest.h"
#include "runtime/ui/window_bars.h"
#include "support/builder/page_session.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <system_error>
#include <utility>

using namespace caliper_host;
using blueprint_test::HeadlessPageUi;
using blueprint_test::PageSession;
using blueprint_test::write_instrument;

namespace {

// A dialog of InstrumentActions over the real queue. The worker reads the list of instruments for the dialog, thus a
// held lock of the workspace holds that list.
struct FileDialog {
    std::filesystem::path ws;
    HeadlessPageUi ui;
    PageSession fixture;
    SavePrompt prompt;
    std::function<void()> menu;   // drawn before the dialog, as a page draws its menus

    explicit FileDialog(const std::string& name) : ws(folder(name)), fixture(ws) { new_instrument("Run 42"); }
    static std::filesystem::path folder(const std::string& name) {
        const auto ws = blueprint_test::fresh_dir(name);
        write_instrument(ws, "meter", "Meter");
        write_instrument(ws, "board", "Board");
        return ws;
    }
    AppSession& app() { return fixture.app; }
    void new_instrument(const std::string& title) {
        REQUIRE(fixture.page.request_new(app(), title));
        fixture.frames_until([&] { return fixture.page.request_answered(nullptr); });
        REQUIRE(fixture.page.take_new());
        fixture.page.enter(app());
    }
    void draw() {
        ui.frame(app(), [&] {
            if (menu) menu();
            prompt.instruments.draw(app());
        });
    }
    void key(ImGuiKey key) { ui.key(key, [&] { draw(); }); }
    void type(const char* text) {
        ImGui::GetIO().AddInputCharactersUTF8(text);
        draw();
    }
    // Opens the dialog and runs `sequence` while the worker waits for the list. The next draw has the list.
    void while_list_loads(const std::function<void()>& open, const std::function<void()>& sequence) {
        fixture.finish_jobs();
        {
            std::error_code ec;
            caliper_workspace::WorkspaceLock hold(app().session()->workspace(), ec);
            REQUIRE_FALSE(ec);
            open();
            draw();
            app().session()->queue().drain();
            draw();
            REQUIRE(shown());
            sequence();
            REQUIRE(app().has_command_jobs());
        }
        fixture.finish_jobs();
    }
    bool shown() const { return ImGui::GetTopMostPopupModal(); }
    // The command that the dialog sent and that did not start yet.
    std::string sent() {
        const auto next = app().session()->queue().peek();
        return next ? next->invocation.name : "";
    }
    void finish() {
        fixture.frames_until([&] {
            draw();
            return !shown();
        });
    }
    bool saved(const std::string& id) const {
        return std::filesystem::exists(ws / "instruments" / id / (id + ".blueprint.toml"));
    }
};

void check_copy_guide(LandingScreen::FileAction action, const char* workspace) {
    FileDialog dialog(workspace);
    std::ofstream(dialog.ws / "instruments/meter/meter.caliper.toml", std::ios::app)
        << "[guide]\nquestion = 'Which channel changed?'\ninstruction = 'Select a channel.'\n";
    dialog.fixture.open("meter");
    auto& actions = dialog.prompt.instruments;
    if (action == LandingScreen::FileAction::save_copy)
        actions.save_original(dialog.app(), "meter");
    else
        actions.act(action, "meter", dialog.prompt);

    // Open as Copy checks the open document before it offers the copy name.
    dialog.fixture.frames_until([&] {
        dialog.prompt.frame(dialog.app());
        dialog.draw();
        return dialog.shown();
    });
    dialog.key(ImGuiKey_Enter);
    dialog.finish();

    const auto copy = parse_manifest_file((dialog.ws / "instruments/meter_copy/meter_copy.caliper.toml").string());
    REQUIRE(copy.ok);
    REQUIRE(copy.manifest.guide);
    CHECK(copy.manifest.guide->question == "Which channel changed?");
    CHECK(copy.manifest.guide->instruction == "Select a channel.");
    const auto open = dialog.app().session()->open_blueprint();
    REQUIRE(open);
    CHECK(open->id == (action == LandingScreen::FileAction::duplicate ? "meter" : "meter_copy"));
}

}  // namespace

TEST_CASE("Duplicate keeps the instrument guide") {
    check_copy_guide(LandingScreen::FileAction::duplicate, "guide-duplicate");
}

TEST_CASE("Open as Copy keeps the instrument guide") {
    check_copy_guide(LandingScreen::FileAction::open_copy, "guide-open-copy");
}

TEST_CASE("Save as Copy keeps the instrument guide") {
    check_copy_guide(LandingScreen::FileAction::save_copy, "guide-save-copy");
}

TEST_CASE("file dialog: a Return while the list of instruments loads acts when the list ends") {
    FileDialog dialog("file-dialog-return");
    auto& actions = dialog.prompt.instruments;
    using Action = LandingScreen::FileAction;
    std::function<void()> open;
    const char* text = "";
    std::string command, made, removed;
    SUBCASE("Save") {
        open = [&] { actions.save_untitled(dialog.app()); };
        text = "Named";
        command = "instrument.save";
        made = "named";
    }
    SUBCASE("Save as Copy") {
        dialog.fixture.open("meter");
        open = [&] { actions.save_original(dialog.app(), "meter"); };
        text = "gauge";
        command = "instrument.save";
        made = "gauge";
    }
    SUBCASE("Rename") {
        open = [&] { actions.act(Action::rename, "meter", dialog.prompt); };
        text = "gauge";
        command = "instrument.rename";
        made = "gauge";
        removed = "meter";
    }
    SUBCASE("Duplicate") {
        open = [&] { actions.act(Action::duplicate, "meter", dialog.prompt); };
        text = "Gauge";
        command = "instrument.copy";
        made = "gauge";
    }
    SUBCASE("Remove") {
        open = [&] { actions.act(Action::remove, "meter", dialog.prompt); };
        command = "instrument.remove";
        removed = "meter";
    }
    dialog.while_list_loads(open, [&] {
        if (*text) dialog.type(text);
        dialog.key(ImGuiKey_Enter);
        CHECK(dialog.sent().empty());
    });
    dialog.draw();   // no second key
    REQUIRE(dialog.sent() == command);
    dialog.finish();
    if (!made.empty()) CHECK(dialog.saved(made));
    if (!removed.empty()) CHECK_FALSE(dialog.saved(removed));
}

TEST_CASE("file dialog: Cancel and a replaced document win over a Return that waits for the list") {
    FileDialog dialog("file-dialog-cancel");
    bool answered = false, saved = true;
    const auto escape = [&] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true); };
    const auto replace = [&] { dialog.new_instrument("Other"); };
    std::function<void()> while_loading = [] {}, with_list = [] {};
    SUBCASE("Escape before the end of the list") { while_loading = escape; }
    SUBCASE("Escape in the frame that has the list") { with_list = escape; }
    SUBCASE("a replaced document before the end of the list") { while_loading = replace; }
    SUBCASE("a replaced document in the frame that has the list") { with_list = replace; }
    dialog.while_list_loads(
        [&] {
            dialog.prompt.instruments.save_untitled(dialog.app(), [&](bool done) {
                answered = true;
                saved = done;
            });
        },
        [&] {
            dialog.key(ImGuiKey_Enter);
            while_loading();
            dialog.draw();
        });
    with_list();
    dialog.draw();
    CHECK(answered);
    CHECK_FALSE(saved);
    CHECK_FALSE(dialog.shown());
    CHECK(dialog.sent() != "instrument.save");

    // The key does not answer the next dialog.
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
    dialog.prompt.instruments.save_untitled(dialog.app());
    dialog.draw();
    dialog.fixture.finish_list();
    dialog.draw();
    CHECK(dialog.shown());
    CHECK(dialog.sent().empty());
    CHECK_FALSE(dialog.saved("run-42"));
    CHECK_FALSE(dialog.saved("other"));
}

TEST_CASE("file dialog: a Return that waits for the list ends at a refused ID and at a changed ID") {
    FileDialog dialog("file-dialog-refused");
    const auto rename = [&] {
        dialog.prompt.instruments.act(LandingScreen::FileAction::rename, "meter", dialog.prompt);
    };
    SUBCASE("the list has the ID") {
        dialog.while_list_loads(rename, [&] {
            dialog.type("board");
            dialog.key(ImGuiKey_Enter);
        });
        dialog.draw();
        CHECK(dialog.sent().empty());
        dialog.key(ImGuiKey_Enter);   // it goes back to the field
        dialog.type("gauge");
    }
    SUBCASE("the ID changes while the list loads") {
        dialog.while_list_loads(rename, [&] {
            dialog.type("gaug");
            dialog.key(ImGuiKey_Enter);
            dialog.key(ImGuiKey_Enter);   // it goes back to the field
            dialog.type("gauge");
        });
    }
    dialog.draw();
    CHECK(dialog.shown());
    CHECK(dialog.sent().empty());
    dialog.key(ImGuiKey_Enter);
    REQUIRE(dialog.sent() == "instrument.rename");
    dialog.finish();
    CHECK(dialog.saved("gauge"));
}

TEST_CASE("file dialog: the Return that presses Remove in a menu does not answer the dialog") {
    FileDialog dialog("file-dialog-menu");
    SUBCASE("the list loads") {}
    SUBCASE("the list is ready") {
        while (!dialog.prompt.instruments.original(dialog.app(), "meter")) dialog.fixture.finish_list();
    }
    bool open_menu = true;
    dialog.menu = [&] {
        ImGui::Begin("page");
        if (std::exchange(open_menu, false)) ImGui::OpenPopup("menu");
        if (ImGui::BeginPopup("menu")) {
            if (ImGui::MenuItem("Remove"))
                dialog.prompt.instruments.act(caliper_ui::TabAction::remove, "meter", dialog.prompt);
            ImGui::EndPopup();
        }
        ImGui::End();
    };
    dialog.draw();
    dialog.key(ImGuiKey_DownArrow);   // to the first item of the menu
    REQUIRE_FALSE(dialog.shown());
    dialog.key(ImGuiKey_Enter);
    REQUIRE(dialog.shown());
    dialog.fixture.finish_list();
    dialog.draw();
    CHECK(dialog.sent().empty());
    CHECK(dialog.saved("meter"));
}
