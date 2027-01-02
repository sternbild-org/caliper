// A headless frame drives the transport. The local history and event recorder
// report the cursor state and the events that each action emits.
#include <doctest/doctest.h>

#include "runtime/blueprint_runtime/blueprint_transport.h"

#include "runtime/blueprint_runtime/component_kit.h"
#include "runtime/blueprint_runtime/control_props.h"
#include "runtime/interface_engine/ui_vm.h"
#include "support/interface_engine/test_backend.h"

#include <core/commands/command_table.h>
#include <core/session/events.h>
#include <core/session/history.h>
#include <core/session/values.h>
#include <core/blueprint/format.h>

#include "implot.h"

#include <functional>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using caliper_host::BlueprintLiveHost;
using caliper_host::BlueprintLook;

namespace {

struct Recorder final : cb::EventSink {
    std::vector<cb::Event> events;
    std::uint64_t push(cb::Event e) override {
        events.push_back(std::move(e));
        return events.size();
    }
    std::vector<std::string> changes() const {
        std::vector<std::string> out;
        for (const auto& e : events) out.push_back(e.fields.value("change", ""));
        return out;
    }
};

const char* kBlueprint =
    "caliper_blueprint = 4\n"
    "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\n"
    "[[control]]\nid = \"time\"\nkind = \"transport\"\nbind = \"cursor\"\n";

cb::TensorData one(float v) {
    cb::TensorResult r = cb::TensorData::allocate(cb::DType::f32, {1});
    REQUIRE(r.error.ok());
    *reinterpret_cast<float*>(r.tensor.mutable_data()) = v;
    return r.tensor;
}

// The session state the transport moves: a blueprint, its kept steps 10 to 50
// and the value store.
struct State {
    blueprint::Blueprint blueprint;
    cb::StepHistory history;
    cb::ValueStore values;
    Recorder events;
    State() {
        blueprint::ParseResult r = blueprint::parse_toml(kBlueprint);
        REQUIRE(r.ok());
        blueprint = r.blueprint;
        history.configure(blueprint);
        values.reset(blueprint);
        for (int step = 10; step <= 50; step += 10) history.append("live:act", step, one(float(step)));
    }
    BlueprintLiveHost host() { return BlueprintLiveHost{&events, nullptr, &values, &history, &blueprint}; }
};

// A headless ImGui context, one window over the display, and the mouse.
struct Ui {
    ImGuiContext* ctx;
    Ui() {
        ctx = ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(800, 200);
        io.DeltaTime = 1.0f / 60.0f;
        frame([] {});
    }
    ~Ui() { ImGui::DestroyContext(ctx); }
    void frame(const std::function<void()>& inside) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(800, 200));
        ImGui::Begin("transport", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        inside();
        ImGui::End();
        ImGui::Render();
    }
    int click(float x, float y, const std::function<bool()>& draw) {
        int changes = 0;
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(x, y);
        frame([&] { changes += draw(); });
        io.AddMouseButtonEvent(0, true);
        frame([&] { changes += draw(); });
        io.AddMouseButtonEvent(0, false);
        frame([&] { changes += draw(); });
        frame([&] { changes += draw(); });
        return changes;
    }
    int key(ImGuiKey k, const std::function<bool()>& handle) {
        int changes = 0;
        ImGuiIO& io = ImGui::GetIO();
        io.AddKeyEvent(k, true);
        frame([&] { changes += handle(); });
        io.AddKeyEvent(k, false);
        frame([&] { changes += handle(); });
        return changes;
    }
};

const ImRect kRow(0, 10, 700, 40);   // the buttons are 30 high: "<" is x 0 to 30

}  // namespace

TEST_CASE("blueprint transport: the cursor supplies the default speed of the control and its menu") {
    State state;
    const double speed = cb::CursorState{}.speed;
    CHECK(state.history.cursor().speed == speed);
    CHECK(caliper_ui::UiCursorInfo{}.speed == speed);
    auto cursor = state.history.cursor();
    cursor.speed = std::numeric_limits<double>::quiet_NaN();
    const auto props = caliper_host::stock::transport_props(state.blueprint.controls.front(), true, cursor, true, true, false);
    CHECK(props.at("speed") == speed);

    // A held cursor exposes the speed menu. Omit speed to exercise the
    // standalone value in the pinned script.
    struct Menu : caliper_ui::test::Backend {
        std::string label;
        std::pair<int, bool> combo(std::string_view, int current, const std::vector<std::string>& items) override {
            label = items.at(static_cast<std::size_t>(current - 1));
            return {current, false};
        }
    } menu;
    const auto* piece = caliper_host::find_library_ui_component("control_transport");
    REQUIRE(piece);
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(piece->ui_source));
    caliper_ui::UiFrameInput input;
    input.width = kRow.GetWidth();
    input.height = kRow.GetHeight();
    input.props = {{"live", false}};
    const auto result = vm.frame(input, menu);
    REQUIRE_MESSAGE(result.error.ok(), result.error.message);
    std::ostringstream expected;
    expected << speed << "/s";
    CHECK(menu.label == expected.str());
}

TEST_CASE("blueprint transport: both command descriptions give the cursor speed at open") {
    std::ostringstream expected;
    expected << "transport: the play speed at open, in steps per second; " << cb::CursorState{}.speed << " when absent.";
    for (const std::string name : {"control.create", "control.patch"}) {
        const auto* command = cb::find_command_descriptor(name);
        REQUIRE(command);
        const auto& fields = command->args.at("properties");
        const auto& options = name == "control.create" ? fields : fields.at("patch").at("properties");
        const auto& speed = options.at("options").at("properties").at("speed");
        CHECK(speed.at("description") == expected.str());
    }
}

TEST_CASE("blueprint transport: the buttons hold, step, play and go live, and each move adds one cursor event") {
    State s;
    Ui ui;
    BlueprintLiveHost host = s.host();
    const blueprint::Control& t = s.blueprint.controls.front();
    auto draw = [&] { return caliper_host::draw_transport_control(t, kRow, BlueprintLook{}, host); };
    CHECK(s.history.cursor().live);
    // "<" steps back from the live step and holds the view.
    CHECK(ui.click(15, 25, draw) == 1);
    CHECK_FALSE(s.history.cursor().live);
    CHECK(s.history.cursor().step == 40);
    // The play button stands after "<" and a gap: it plays now.
    CHECK(ui.click(50, 25, draw) == 1);
    CHECK(s.history.cursor().playing);
    // A click on it again holds the view.
    CHECK(ui.click(50, 25, draw) == 1);
    CHECK_FALSE(s.history.cursor().playing);
    CHECK(s.events.changes() == std::vector<std::string>{"moved", "playing", "held"});
    for (const auto& e : s.events.events) CHECK(e.origin == "ui");
    // A hold never pauses the run: the transport has no run control here and
    // needs none.
}

TEST_CASE("blueprint transport: the keys step, go to the first step and go live, unless a text field holds them") {
    State s;
    Ui ui;
    BlueprintLiveHost host = s.host();
    auto keys = [&] { return caliper_host::handle_transport_keys(s.blueprint, host); };
    CHECK(ui.key(ImGuiKey_LeftArrow, keys) == 1);
    CHECK(s.history.cursor().step == 40);
    CHECK(ui.key(ImGuiKey_Home, keys) == 1);
    CHECK(s.history.cursor().step == 10);
    CHECK(ui.key(ImGuiKey_RightArrow, keys) == 1);
    CHECK(s.history.cursor().step == 20);
    CHECK(ui.key(ImGuiKey_End, keys) == 1);
    CHECK(s.history.cursor().live);
    CHECK(s.history.cursor().step == 50);
    // keys = false turns them off.
    s.blueprint.controls.front().options.keys = false;
    CHECK(ui.key(ImGuiKey_LeftArrow, keys) == 0);
    CHECK(s.history.cursor().live);
}

// A host that submits the person's commands, as the app and the person's browser window do: the
// session has one cursor, thus each move goes to the outbox as the cursor that the person wants, and
// the transport moves no cursor of its own.
TEST_CASE("blueprint transport: with a session host, the buttons and keys send cursor commands and move nothing") {
    State s;
    Ui ui;
    std::vector<cb::CommandInvocation> outbox;
    cb::PageFrame frame;
    frame.cursor = s.history.cursor();
    frame.kept_steps = s.history.kept_steps();
    BlueprintLiveHost host;
    host.frame = &frame;
    host.commands = &outbox;
    const blueprint::Control& t = s.blueprint.controls.front();
    auto draw = [&] { return caliper_host::draw_transport_control(t, kRow, BlueprintLook{}, host); };
    auto keys = [&] { return caliper_host::handle_transport_keys(s.blueprint, host); };
    CHECK(ui.click(15, 25, draw) == 1);   // "<" from the live step
    CHECK(ui.click(50, 25, draw) == 1);   // the cursor is still live: hold
    CHECK(ui.key(ImGuiKey_Home, keys) == 1);
    CHECK(ui.key(ImGuiKey_End, keys) == 0);   // the cursor is still live
    CHECK(s.history.cursor().live);
    CHECK(s.events.events.empty());
    std::vector<std::pair<std::string, nlohmann::json>> sent;
    for (const auto& inv : outbox) {
        CHECK(inv.origin == cb::CommandOrigin::ui);
        CHECK(inv.source_panel == "time");
        CHECK_FALSE(inv.control_attachment);
        sent.push_back({inv.name, inv.args});
    }
    CHECK(sent == std::vector<std::pair<std::string, nlohmann::json>>{
                      {"cursor.step", {{"count", -1}}},
                      {"cursor.set", {{"live", false}, {"playing", false}}},
                      {"cursor.set", {{"step", 10}, {"live", false}, {"playing", false}}}});
}

TEST_CASE("blueprint transport: a second press starts from the cursor that the window asked for") {
    State s;
    Ui ui;
    std::vector<cb::CommandInvocation> outbox;
    cb::PageFrame frame;
    frame.cursor = s.history.cursor();
    frame.kept_steps = s.history.kept_steps();
    REQUIRE(frame.cursor.live);
    BlueprintLiveHost host;
    host.frame = &frame;
    host.commands = &outbox;
    const blueprint::Control& t = s.blueprint.controls.front();
    auto draw = [&] { return caliper_host::draw_transport_control(t, kRow, BlueprintLook{}, host); };
    auto keys = [&] { return caliper_host::handle_transport_keys(s.blueprint, host); };
    // The person held the page, and the frame is still live.
    host.asked_cursor = frame.cursor;
    host.asked_cursor->live = false;
    CHECK(ui.click(50, 25, draw) == 1);   // play
    CHECK(ui.key(ImGuiKey_End, keys) == 1);
    REQUIRE(outbox.size() == 2);
    CHECK(outbox[0].args == nlohmann::json{{"playing", true}});
    CHECK(outbox[1].args == nlohmann::json{{"live", true}});
    // The person went live, and the frame still holds step 10.
    host.asked_cursor->live = true;
    frame.cursor.live = false;
    frame.cursor.step = 10;
    CHECK(ui.key(ImGuiKey_End, keys) == 0);
    CHECK(ui.click(50, 25, draw) == 1);   // hold
    CHECK(outbox.back().args == nlohmann::json{{"live", false}, {"playing", false}});
}

TEST_CASE("blueprint transport: play moves the cursor once a frame at its speed and goes live at the newest step") {
    State s;
    BlueprintLiveHost host = s.host();
    cb::CursorState want = s.history.cursor();
    want.live = false;
    want.step = 10;
    want.playing = true;
    want.speed = 20;
    s.history.set_cursor(want);
    caliper_host::tick_transport(host, 0.5);
    CHECK(s.history.cursor().step == 20);
    caliper_host::tick_transport(host, 2.0);
    CHECK(s.history.cursor().live);
    CHECK(s.events.events.empty());   // play and live moves add no event
}
