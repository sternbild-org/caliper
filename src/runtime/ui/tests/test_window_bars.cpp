// The shared bars of a window: what each draws for its input, and the one request that a press gives.

#include <doctest/doctest.h>

#include "runtime/ui/control_press.h"
#include "runtime/ui/save_question.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/ui/window_bars.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace caliper_ui;
using caliper_builder::PageTab;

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

PageTab tab(std::string id, std::string name) {
    PageTab out;
    out.id = std::move(id);
    out.name = std::move(name);
    return out;
}

}  // namespace

TEST_CASE("tab row: a press gives the tab to open and the row keeps the current tab") {
    BarsUi ui;
    TabRow row;
    std::vector<PageTab> tabs = {tab("a", "Class Separation"), tab("b", "Digit Occlusion"), tab("c", "Broken")};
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
    std::vector<PageTab> tabs = {tab("a", "Class Separation"), tab("b", "Digit Occlusion")};
    tabs[0].original = true;
    const std::set<std::string> read_only = {"a"};
    const std::string current = "a";
    bool file_actions = false, make = false;
    const auto draw = [&](const std::string& press = {}) {
        return ui.frame([&] { return row.draw({tabs, current, false, file_actions, make, &read_only}, ui.items); }, press);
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
    std::vector<PageTab> tabs = {tab("a", "Class Separation"), tab("b", "Digit Occlusion")};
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
    const float shown = width("a");
    tabs[0].unread = true;
    CHECK(width("a") == shown);
}

TEST_CASE("tab list: a window without an instrument takes the first one that opens") {
    std::vector<PageTab> tabs = {tab("a", "Broken"), tab("b", "Digit Occlusion"), tab("c", "Class Separation")};
    tabs[0].refusal = "It does not load.";
    CHECK(caliper_builder::first_available(tabs) == "b");
    CHECK(caliper_builder::first_available({tabs[0]}).empty());
    CHECK(caliper_builder::first_available({}).empty());
}

TEST_CASE("page bar: it draws the actions of its window and gives the pressed one") {
    BarsUi ui;
    PageBarInput bar;
    bar.leading = {{"page:home", "Home"}};
    bar.title = "Class Separation";
    const auto draw = [&](const std::string& press = {}) {
        return ui.frame([&] { return draw_page_bar(bar, ui.items); }, press);
    };
    draw();
    CHECK(ui.items.size() == 2);   // no action, no menu
    CHECK(ui.items.at("page:home").Max.x < ui.items.at("page:title").Min.x);

    bar.actions = {{"page:run", "Run Again"}, {"page:browser", "Open in browser"}, {"page:command", "Command", "Ctrl K"}};
    bar.actions[0].primary = true;
    bar.actions[1].enabled = false;
    bar.actions[1].note = "save the instrument first";
    CHECK(draw().action.empty());
    CHECK(ui.items.at("page:run").Max.x < ui.items.at("page:browser").Min.x);
    CHECK(ui.items.at("page:browser").Max.x < ui.items.at("page:command").Min.x);
    CHECK(ui.items.at("page:command").Max.x == doctest::Approx(ImGui::GetIO().DisplaySize.x - sternbild::metric::pad).epsilon(0.02));
    CHECK_FALSE(ui.drawn("page:actions"));
    for (const char* name : {"page:home", "page:run", "page:command"}) CHECK(draw(name).action == name);
    CHECK(draw("page:browser").action.empty());
    CHECK_FALSE(ui.taken);

    // The command input takes the place of the title.
    float room = 0.0f;
    bar.command_input = {200.0f, [&](float width, bool) { room = width; }};
    draw();
    CHECK_FALSE(ui.drawn("page:title"));
    CHECK(room >= 200.0f);
}

TEST_CASE("page bar: Stop names its run and takes one press") {
    BarsUi ui;
    CHECK_FALSE(stop_action({}));
    PageBarInput bar;
    bar.actions = {*stop_action({"mnist-2", false})};
    const auto draw = [&](const std::string& press = {}) {
        return ui.frame([&] { return draw_page_bar(bar, ui.items); }, press).action;
    };
    CHECK(bar.actions[0].label == "Stop");
    CHECK(bar.actions[0].note.find("mnist-2") != std::string::npos);
    CHECK(draw("page:stop") == "page:stop");
    bar.actions = {*stop_action({"mnist-2", true})};
    CHECK(bar.actions[0].label == "Stopping");
    CHECK(draw("page:stop").empty());
    CHECK_FALSE(ui.taken);
}

TEST_CASE("page bar: a double click on Run does not press the Stop that takes its place") {
    BarsUi ui;
    PageBarInput bar;
    const BarAction run = run_action(false);
    CHECK(run.label == "Run");
    CHECK(run_action(true).label == "Run Again");
    const auto draw = [&] { return ui.frame([&] { return draw_page_bar(bar, ui.items); }).action; };
    ImVec2 at;
    const auto click = [&] {
        ImGui::GetIO().AddMousePosEvent(at.x, at.y);
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        draw();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        return draw();
    };
    const auto later = [&] {   // a later click is no double click
        ImGui::GetIO().DeltaTime = 2.0f * ImGui::GetIO().MouseDoubleClickTime;
        draw();
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
    };
    bar.actions = {run};
    draw();
    const ImRect run_place = ui.items.at("page:run");
    bar.actions = {*stop_action({"mnist", false})};
    draw();
    // The two controls share a place at the right end of the bar.
    at = ImVec2(run_place.Max.x - 4.0f, run_place.GetCenter().y);
    REQUIRE(ui.items.at("page:stop").Contains(at));
    ImGui::GetIO().AddMousePosEvent(at.x, at.y);
    draw();

    bar.actions = {run};
    CHECK(click() == "page:run");
    bar.actions = {*stop_action({"mnist", false})};
    CHECK(click().empty());
    later();
    CHECK(click() == "page:stop");
    bar.actions = {run};
    CHECK(click().empty());
    later();
    CHECK(click() == "page:run");

    // A page shows the control dim while an earlier press waits.
    later();
    bar.actions[0].enabled = false;
    CHECK(click().empty());
}

TEST_CASE("page bar: a bar without an item takes no space") {
    BarsUi ui;
    PageBarInput bar;
    const auto top = [&] {
        ui.frame([&] { return draw_page_bar(bar, ui.items); });
        return ImGui::GetMainViewport()->WorkPos.y;
    };
    CHECK(top() == 0.0f);
    CHECK(ui.items.empty());
    bar.stays = true;   // the items come and go, and the instrument below keeps its place
    top();
    CHECK(top() > 0.0f);
    CHECK(ui.items.empty());
    bar.stays = false;
    top();
    CHECK(top() == 0.0f);
    bar.title = "Class Separation";
    top();
    CHECK(top() > 0.0f);   // ImGui gives the space of a bar to the next frame
    CHECK(ui.drawn("page:title"));
}

TEST_CASE("page bar: a narrow bar has its actions in one menu, and then the group too") {
    BarsUi ui;
    PageBarInput bar;
    bar.leading = {{"page:home", "Home"}};
    bar.title = "Class Separation";
    bar.actions = {{"page:run", "Run"}, {"page:browser", "Open in browser"}, {"page:command", "Command"}};
    enum { None, Bar, Popup } group = None;
    bar.group = {120.0f, [&](float room, bool in_popup) {
        group = in_popup ? Popup : Bar;
        if (!in_popup) CHECK(room >= 120.0f);
        ImGui::Button("Group", ImVec2(120.0f, 0.0f));
    }};
    PageBarRequest request;
    const auto draw = [&](const std::string& press = {}) {
        group = None;
        return request = ui.frame([&] { return draw_page_bar(bar, ui.items); }, press);
    };
    draw();
    CHECK(ui.drawn("page:run"));
    CHECK(ui.drawn("page:title"));
    CHECK(group == Bar);

    ImGui::GetIO().DisplaySize.x = 330.0f;   // room for the group and the menu
    draw();
    CHECK(ui.drawn("page:actions"));
    CHECK_FALSE(ui.drawn("page:run"));
    CHECK_FALSE(ui.drawn("page:title"));
    CHECK(group == Bar);
    CHECK_FALSE(request.group_hidden);
    draw("page:actions");
    CHECK(ui.taken);
    draw();
    CHECK(ui.drawn("page:run"));
    CHECK(group == Bar);
    CHECK(draw("page:browser").action == "page:browser");
    draw();
    CHECK_FALSE(ui.drawn("page:run"));   // a press closes the menu

    ImGui::GetIO().DisplaySize.x = 200.0f;
    draw();
    CHECK(group == None);
    CHECK(request.group_hidden);
    draw("page:actions");
    draw();
    CHECK(group == Popup);
    CHECK_FALSE(request.group_hidden);
    CHECK(ui.drawn("page:command"));
}

TEST_CASE("status bar: each item shows whole or not at all, and the items go in the order of their facts") {
    BarsUi ui;
    const auto text = [](StatusFact fact, const char* shown) { return StatusItem{fact, shown, {}, shown}; };
    StatusItem run{StatusFact::run, {}, {}, "run"};
    run.width = 120.0f;
    run.draw = [] {
        ImGui::Button("Run", ImVec2(120.0f, 0.0f));
        return ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    };
    // The places in the bar are the ones of an instrument.
    const std::vector<StatusItem> items = {
        text(StatusFact::renderer, "METAL"), text(StatusFact::device, "Device"), text(StatusFact::permission, "Allow all"),
        text(StatusFact::address, "api 127.0.0.1:1"), run,
        text(StatusFact::connection, "local"), text(StatusFact::workspace, "workspace"), text(StatusFact::panels, "2 panels"),
        text(StatusFact::sources, "11 sources"), text(StatusFact::unsaved, "unsaved"), text(StatusFact::refusal, "refused")};
    const std::vector<std::string> order = {"11 sources", "2 panels", "workspace", "METAL", "Device",
                                            "api 127.0.0.1:1", "local", "unsaved", "run", "refused", "Allow all"};
    std::size_t gone = 0;
    for (float width = 1200.0f; width >= 20.0f; width -= 10.0f) {
        CAPTURE(width);
        ImGui::GetIO().DisplaySize.x = width;
        ui.frame([&] {
            sternbild::status_bar_begin();
            draw_status_items(items, ui.items);
            sternbild::status_bar_end();
            return 0;
        });
        const std::size_t before = gone;
        gone = order.size() - ui.items.size();
        CHECK(gone >= before);
        for (std::size_t i = 0; i < order.size(); ++i) CHECK(ui.drawn(order[i]) == (i >= gone));
        float end = 0.0f;   // of the item before
        for (const StatusItem& item : items) {
            if (!ui.drawn(item.name)) continue;
            CHECK(ui.items[item.name].Min.x > end);
            end = ui.items[item.name].Max.x;
        }
        CHECK(end <= width);
    }
    CHECK(gone == order.size());
}

TEST_CASE("save question: a button gets its place when the modal shows, and it keeps that place") {
    BarsUi ui;
    caliper_builder::SaveQuestion question;
    question.id = "1";
    question.name = "Class Separation";
    question.state = caliper_builder::SaveQuestion::State::asking;
    const auto draw = [&] { return draw_save_question(question, &ui.items); };
    // Dear ImGui measures a new modal in a hidden frame, and it centers the modal after that.
    ui.frame(draw);
    CHECK(ui.items.empty());
    ui.frame(draw);
    REQUIRE(ui.drawn("save:save"));
    CHECK(ui.drawn("save:cancel"));
    CHECK(ui.drawn("save:dont-save"));
    const ImRect first = ui.items.at("save:save");
    ui.frame(draw);
    CHECK(ui.items.at("save:save").Min.x == first.Min.x);
    CHECK(ui.items.at("save:save").Min.y == first.Min.y);
}

TEST_CASE("save question: the modal stays after an answer and closes when the question ends") {
    BarsUi ui;
    std::optional<caliper_builder::SaveQuestion> question{{"1", "Class Separation", caliper_builder::SaveQuestion::State::asking}};
    const auto draw = [&] { return draw_save_question(question, &ui.items); };
    ui.frame(draw);
    ui.frame(draw);
    const BarItems shown = ui.items;
    REQUIRE(shown.size() == 3);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
    CHECK(ui.frame(draw) == caliper_builder::SaveAnswer::cancel);
    // The app did not take the answer yet, thus the question is open and its buttons are dim.
    question->state = caliper_builder::SaveQuestion::State::saving;
    CHECK_FALSE(ui.frame(draw));
    REQUIRE(ui.items.size() == shown.size());
    for (const auto& [name, rect] : shown) {
        CHECK(ui.items.at(name).Min.x == rect.Min.x);
        CHECK(ui.items.at(name).Min.y == rect.Min.y);
    }
    question.reset();
    ui.frame(draw);
    CHECK_FALSE(ImGui::GetTopMostPopupModal());
}
