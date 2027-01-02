// Library resolution and panel draws through the component kit.
#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/luau_checks.h"
#include "runtime/blueprint_runtime/blueprint_live_host.h"
#include "runtime/blueprint_runtime/blueprint_offscreen.h"
#include "runtime/blueprint_runtime/component_kit.h"
#include "runtime/blueprint_runtime/control_props.h"
#include "runtime/interface_engine/ui_vm.h"
#include "support/interface_engine/test_backend.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"

#include <core/blueprint/format.h>
#include <core/blueprint/validate.h>
#include <core/session/piece_commands.h>
#include <core/session/piece_library.h>
#include <core/session/values.h>

#include <doctest/doctest.h>

#include <imgui_internal.h>
#include <implot.h>
#include <implot3d.h>

#include "runtime/interface_engine/ui_vm.h"
#include "support/interface_engine/test_backend.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using nlohmann::json;

namespace {

struct HeadlessUi {
    ImGuiContext* ctx = nullptr;
    ImPlotContext* plot = nullptr;
    explicit HeadlessUi(float height = 200) {
        ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(ctx);
        plot = ImPlot::CreateContext();
        ImPlot::SetCurrentContext(plot);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
        io.DisplaySize = ImVec2(640, height);
        io.DeltaTime = 1.0f / 60.0f;
        frame([] {});
    }
    ~HeadlessUi() {
        ImPlot::DestroyContext(plot);
        ImGui::DestroyContext(ctx);
    }

    void frame(const std::function<void()>& inside) {
        ImGui::SetCurrentContext(ctx);
        ImPlot::SetCurrentContext(plot);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::Begin("##kit_test", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        inside();
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::Render();
        render_textures();
    }

    // The part of a renderer: serve the texture requests, then read the texture of each command.
    void render_textures() {
        for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
            if (texture->Status == ImTextureStatus_WantCreate || texture->Status == ImTextureStatus_WantUpdates) {
                texture->SetTexID(reinterpret_cast<ImTextureID>(texture));
                texture->SetStatus(ImTextureStatus_OK);
            } else if (texture->Status == ImTextureStatus_WantDestroy && texture->UnusedFrames > 0) {
                texture->SetTexID(ImTextureID_Invalid);
                texture->SetStatus(ImTextureStatus_Destroyed);
            }
        }
        for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists)
            for (const ImDrawCmd& command : list->CmdBuffer)
                if (!command.UserCallback && command.ElemCount) CHECK(command.GetTexID() != ImTextureID_Invalid);
    }
};

struct EventRecorder final : cb::EventSink {
    std::vector<cb::Event> events;
    std::uint64_t push(cb::Event e) override {
        events.push_back(std::move(e));
        return events.size();
    }
};

std::string read_text_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), "failed to open " << path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

caliper_host::BlueprintPanelView panel_view(std::string id, blueprint::Primitive kind) {
    caliper_host::BlueprintPanelView view;
    view.data.id = std::move(id);
    view.data.primitive = kind;
    return view;
}

}  // namespace

TEST_CASE("component kit: panel and control naming covers every frozen primitive and active control kind") {
    CHECK(blueprint::kFrozenPanelPrimitives.size() == 8u);
    CHECK(caliper_host::panel_component_name(blueprint::Primitive::series) == "panel_series");
    CHECK(caliper_host::panel_component_name(blueprint::Primitive::heatmap) == "panel_heatmap");
    CHECK(caliper_host::panel_component_name(blueprint::Primitive::points) == "panel_points");
    CHECK(caliper_host::panel_component_name(blueprint::Primitive::histogram) == "panel_histogram");
    CHECK(caliper_host::panel_component_name(blueprint::Primitive::table) == "panel_table");
    CHECK(caliper_host::panel_component_name(blueprint::Primitive::image) == "panel_image");
    CHECK(caliper_host::panel_component_name(blueprint::Primitive::text) == "panel_text");
    CHECK(caliper_host::panel_component_name(blueprint::Primitive::scene) == "panel_scene");
    CHECK(caliper_host::panel_component_name(blueprint::Primitive::ui) == "");

    for (blueprint::Primitive prim : blueprint::kFrozenPanelPrimitives) {
        CHECK(!caliper_host::panel_component_name(prim).empty());
    }

    CHECK(caliper_host::control_component_name(blueprint::ControlKind::slider) == "control_slider");
    CHECK(caliper_host::control_component_name(blueprint::ControlKind::button) == "control_button");
    CHECK(caliper_host::control_component_name(blueprint::ControlKind::transport) == "control_transport");
}

TEST_CASE("component names borrow the newest manifest in the library cache") {
    const auto check = [](std::string_view name) {
        CAPTURE(name);
        const auto* component = caliper_host::find_library_ui_component(name);
        REQUIRE(component);
        // Equal text in a second string cannot prove that the cache owns this view.
        CHECK(static_cast<const void*>(name.data()) == static_cast<const void*>(component->name.data()));
    };
    for (auto primitive : blueprint::kFrozenPanelPrimitives) check(caliper_host::panel_component_name(primitive));
    for (const auto& piece : cb::PieceLibrary::builtin().pieces()) {
        constexpr std::string_view prefix = "control_";
        if (!piece.ui || piece.name.compare(0, prefix.size(), prefix) != 0) continue;
        const auto kind = blueprint::control_kind_from_name(std::string_view(piece.name).substr(prefix.size()));
        REQUIRE(kind.has_value());
        CHECK(caliper_host::control_component_name(*kind) == piece.name);
        check(caliper_host::control_component_name(*kind));
    }
}

TEST_CASE("component kit: find_library_ui_component resolves and caches all eleven stock panel and control components") {
    for (const char* name : {"control_slider", "control_button", "control_transport",
                             "panel_series", "panel_heatmap", "panel_points", "panel_histogram",
                             "panel_table", "panel_image", "panel_text", "panel_scene"}) {
        CAPTURE(name);
        const std::set<std::string> changed = {"control_slider", "control_transport", "panel_scene", "panel_text"};
        const std::uint32_t newest = changed.count(name) != 0 ? 2 : 1;
        const caliper_host::LibraryUiComponent* a = caliper_host::find_library_ui_component(name);
        const caliper_host::LibraryUiComponent* b = caliper_host::find_library_ui_component(name, newest);
        REQUIRE(a != nullptr);
        CHECK(a == b);
        CHECK(a->name == name);
        CHECK(a->version == newest);
        CHECK(a->hash.rfind("sha256:", 0) == 0);
        CHECK(a->frame_ms > 0.0);
        CHECK(!a->ui_source.empty());
    }

    CHECK(caliper_host::find_library_ui_component("control_slider", 0) == nullptr);
    CHECK(caliper_host::find_library_ui_component("panel_text", 3) == nullptr);
    CHECK(caliper_host::find_library_ui_component("control_nonexistent", 1) == nullptr);
    CHECK(caliper_host::find_library_ui_component("") == nullptr);
}

TEST_CASE("component kit: token-only verifier rejects non-token styles and passes every built-in kit component") {
    // Rejects theme.rgba(), 0x hex literals, numeric font sizes, and display font refs.
    {
        const auto r = caliper_host::check_component_tokens("local c = theme.rgba(255, 0, 0, 255)\n");
        CHECK_FALSE(r.ok());
        REQUIRE(!r.violations.empty());
        CHECK(r.violations[0].code == "component.raw_rgba");
    }
    {
        const auto r = caliper_host::check_component_tokens("local c = theme[\"rgba\"](255, 0, 0)\n");
        CHECK_FALSE(r.ok());
        REQUIRE(!r.violations.empty());
        CHECK(r.violations[0].code == "component.raw_rgba");
    }
    {
        const auto r = caliper_host::check_component_tokens("local col = 0xff112233\n");
        CHECK_FALSE(r.ok());
        REQUIRE(!r.violations.empty());
        CHECK(r.violations[0].code == "component.hex_color");
    }
    {
        const auto r = caliper_host::check_component_tokens("canvas.text(0, 0, \"hi\", theme.text, { size = 14 })\n");
        CHECK_FALSE(r.ok());
        REQUIRE(!r.violations.empty());
        CHECK(r.violations[0].code == "component.literal_font_size");
    }
    {
        const auto r = caliper_host::check_component_tokens("local d = theme.display\n");
        CHECK_FALSE(r.ok());
        REQUIRE(!r.violations.empty());
        CHECK(r.violations[0].code == "component.display_font");
    }
    {
        const auto r = caliper_host::check_component_tokens("local opts = { font = \"Sternbild Display\" }\n");
        CHECK_FALSE(r.ok());
        REQUIRE(!r.violations.empty());
        CHECK(r.violations[0].code == "component.display_font");
    }

    // Ignores comments and valid Sternbild tokens.
    {
        const auto r = caliper_host::check_component_tokens(
            "-- theme.rgba(1, 2, 3) 0xdeadbeef size = 12 theme.display\n"
            "--[[ 0x1234 size = 16 ]]\n"
            "canvas.text(0, 0, \"ok\", theme.secondary, { size = theme.small_size })\n");
        CHECK(r.ok());
    }

    // Every built-in panel_* and control_* library component passes token-only verification.
    const cb::PieceLibrary& lib = cb::PieceLibrary::builtin();
    int kit_components_checked = 0;
    for (const blueprint::Piece& piece : lib.pieces()) {
        const bool is_kit = piece.name.rfind("panel_", 0) == 0 || piece.name.rfind("control_", 0) == 0;
        if (!is_kit) continue;
        CAPTURE(piece.name);
        REQUIRE(piece.ui.has_value());
        const auto it = piece.files.find("ui.luau");
        REQUIRE(it != piece.files.end());
        const auto check = caliper_host::check_component_tokens(it->second);
        CHECK_MESSAGE(check.ok(),
                      (check.violations.empty() ? std::string() : check.violations[0].code + ": " + check.violations[0].message));
        ++kit_components_checked;
    }
    CHECK(kit_components_checked == 11);
}

TEST_CASE("component kit: host cache persists across frames and collects stale entries") {
    HeadlessUi ui;
    const caliper_host::LibraryUiComponent* comp = caliper_host::find_library_ui_component("control_slider");
    REQUIRE(comp != nullptr);

    caliper_ui::UiPanelHost* h1 = nullptr;
    caliper_ui::UiPanelHost* h2 = nullptr;
    ImGuiID id_a = 0;
    ImGuiID id_b = 0;
    ui.frame([&] {
        id_a = ImGui::GetID("slider_a");
        id_b = ImGui::GetID("slider_b");
        h1 = caliper_host::acquire_component_host(id_a, *comp, "control:a");
        caliper_host::acquire_component_host(id_b, *comp, "control:b");
        CHECK(caliper_host::component_host_count() == 2u);
    });
    REQUIRE(h1 != nullptr);

    ui.frame([&] {
        h2 = caliper_host::acquire_component_host(id_a, *comp, "control:a");
        CHECK(h2 == h1);
    });

    // Advance several frames touching only id_a; id_b becomes stale and is evicted.
    for (int i = 0; i < 6; ++i) {
        ui.frame([&] { caliper_host::acquire_component_host(id_a, *comp, "control:a"); });
    }
    ui.frame([&] {
        const std::size_t evicted = caliper_host::collect_component_hosts(/*max_idle_frames=*/3);
        CHECK(evicted == 1u);
        CHECK(caliper_host::component_host_count() == 1u);
    });
}

TEST_CASE("component kit: all eleven stock control and panel components render standalone without props") {
    HeadlessUi ui;
    caliper_host::BlueprintLook look;
    for (const char* name : {"control_slider", "control_button", "control_transport",
                             "panel_series", "panel_heatmap", "panel_points", "panel_histogram",
                             "panel_table", "panel_image", "panel_text", "panel_scene"}) {
        CAPTURE(name);
        const bool is_ctrl = std::string_view(name).rfind("control_", 0) == 0;
        const float w = is_ctrl ? 560.0f : 420.0f;
        const float h = is_ctrl ? 30.0f : 180.0f;
        const caliper_host::LibraryUiComponent* comp = caliper_host::find_library_ui_component(name);
        REQUIRE(comp != nullptr);
        caliper_ui::UiPanelDrawOutput out;
        ui.frame([&] {
            const ImGuiID id = ImGui::GetID(name);
            caliper_ui::UiPanelHost* host = caliper_host::acquire_component_host(id, *comp, std::string("standalone:") + name);
            REQUIRE(host != nullptr);
            caliper_ui::UiFrameInput input;
            input.panel_id = "standalone";
            input.width = w;
            input.height = h;
            input.flush_padding = true;
            input.control_chrome = is_ctrl;
            out = host->draw(ImVec2(0, 0), ImVec2(w, h), input, caliper_host::component_ui_look(look));
        });
        CHECK_MESSAGE(out.error.ok(), out.error.message);
        CHECK_FALSE(out.error_card);
        CHECK(out.clipped_text.empty());
        CHECK(out.overlapping_text.empty());
    }
}

namespace {

namespace stock = caliper_host::stock;

enum class Probe { defaults, properties, commands };

struct ControlBackend : caliper_ui::test::Backend {
    bool activate = false;
    std::vector<caliper_ui::UiCommandCall> commands;
    bool button(std::string_view, float, float) override { return activate; }
    bool item_deactivated_after_edit() const override { return activate; }
    std::pair<int, bool> combo(std::string_view, int current, const std::vector<std::string>&) override {
        return {activate ? 1 : current, activate};
    }

    std::optional<stock::SliderValues> slider_values;
    float title_width = 0;

    std::pair<double, bool> slider_ex(std::string_view, double value, double lo, double hi,
                                      const caliper_ui::UiSliderOptions& options) override {
        slider_values = stock::SliderValues{lo, hi, value, options.logarithmic};
        return {activate ? hi : value, activate};
    }

    void text_within(std::string_view label, bool, bool, float width) override {
        if (label == "Control") title_width = width;
    }
};

// Each pinned script can also run without the blueprint host. Observe the actual
// reads of the script through a proxy, including optional properties when set.
ControlBackend draw_stock(blueprint::ControlKind kind, json props, float width, Probe probe) {
    const auto* piece = caliper_host::find_library_ui_component(caliper_host::control_component_name(kind));
    REQUIRE(piece);
    std::string source = piece->ui_source;
    if (probe == Probe::properties) {
        // The button and transport carry the host id without a script binding to it.
        if (kind != blueprint::ControlKind::slider) CHECK(props.erase("id") == 1);
        source = "local piece = (function()\n" + source + R"(
            end)()
            return { draw = function(ctx: UiContext)
                local original = assert(ctx.props)
                local read: { [string]: boolean } = {}
                local props: any = setmetatable({}, { __index = function(_: any, key: string): any
                    assert(original[key] ~= nil, "missing property " .. key)
                    read[key] = true
                    return original[key]
                end })
                local input = table.clone(ctx)
                input.props = props
                piece.draw(input)
                for key in pairs(original) do assert(read[key], "unused property " .. key) end
            end }
        )";
    }
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(source), vm.diagnostic().message);
    caliper_ui::UiFrameInput input;
    input.width = width;
    input.height = 32;
    input.props = std::move(props);
    ControlBackend backend;
    backend.activate = probe == Probe::commands;
    auto result = vm.frame(input, backend);
    REQUIRE_MESSAGE(result.error.ok(), result.error.message);
    backend.commands = std::move(result.commands);
    return backend;
}

}  // namespace

TEST_CASE("component kit: stock scripts read the properties of each control") {
    blueprint::Control control;
    control.id = "gain";
    control.title = "Control";
    control.options.step = 0.25;
    const auto slider = stock::slider_props(control, *control.title, "value", control.id, {}, false, "");
    const auto button = stock::button_props(control, "Start", "action", "start", "example", "");
    const auto transport = stock::transport_props(control, true, {}, true, true, false);
    draw_stock(blueprint::ControlKind::slider, slider, 480, Probe::properties);
    draw_stock(blueprint::ControlKind::button, button, 480, Probe::properties);
    draw_stock(blueprint::ControlKind::transport, transport, 480, Probe::properties);
}

TEST_CASE("component kit: an omitted slider property has the host default") {
    for (const auto& props : {json::object(), json{{"min", 3}}, json{{"min", -2}}}) {
        const auto backend = draw_stock(blueprint::ControlKind::slider, props, 480, Probe::defaults);
        const auto expected = props.empty() ? stock::SliderValues{} : stock::SliderValues{props.at("min").get<double>()};
        REQUIRE(backend.slider_values);
        CHECK(backend.slider_values->min == expected.min);
        CHECK(backend.slider_values->max == expected.max);
        CHECK(backend.slider_values->value == expected.value);
        CHECK(backend.slider_values->log == expected.log);
    }
}

TEST_CASE("component kit: transport uses the stock slider title width in narrow and wide rows") {
    const json props = {{"title", "Control"}};
    for (const float width : {120.f, 480.f}) {
        const auto slider = draw_stock(blueprint::ControlKind::slider, props, width, Probe::defaults);
        const auto transport = draw_stock(blueprint::ControlKind::transport, props, width, Probe::defaults);
        REQUIRE(slider.title_width > 0);
        CHECK(transport.title_width == slider.title_width);
    }
}

TEST_CASE("component kit: the transport reads each stock button and speed command") {
    cb::CursorState cursor;
    cursor.live = false;
    const auto props = stock::transport_props({}, false, cursor, true, true, false);
    const auto calls = draw_stock(blueprint::ControlKind::transport, props, 640, Probe::commands).commands;
    using Action = stock::TransportAction;
    std::vector<Action> actions;
    std::vector<double> speeds;
    for (const auto& call : calls) {
        if (const auto action = stock::transport_action(call)) actions.push_back(*action);
        else if (const auto speed = stock::transport_speed(call)) speeds.push_back(*speed);
        else FAIL("Unknown transport command");
    }
    CHECK(actions == std::vector<Action>{Action::back, Action::play_hold, Action::forward, Action::live});
    CHECK(speeds == std::vector<double>{1});
}

TEST_CASE("component kit: a slider supplies an edit and the host supplies its target") {
    for (bool parameter : {true, false}) {
        const auto props = stock::slider_props({}, "Gain", parameter ? "param" : "state", "gain", {}, false, "");
        auto calls = draw_stock(blueprint::ControlKind::slider, props, 480, Probe::commands).commands;
        REQUIRE(calls.size() == 1);
        auto& call = calls.front();
        const char* target = parameter ? "name" : "key";
        CHECK(call.args.at(target) == "gain");
        if (parameter) {
            CHECK(call.args.at("changed") == true);
            CHECK(call.args.at("committed") == true);
        }
        call.args[target] = "other";
        const auto edit = stock::slider_edit(call, parameter);
        REQUIRE(edit);
        CHECK(edit->value == stock::SliderValues{}.max);
        CHECK(edit->committed);
        CHECK(edit->changed == parameter);
        CHECK_FALSE(stock::slider_edit(call, !parameter));
    }
}

TEST_CASE("component kit: a button cannot redirect its bound action or run operation") {
    using Kind = blueprint::ControlTarget::Kind;
    for (const std::string name : {"start", "pause", "resume"}) {
        const bool action = name == "start";
        const auto props = stock::button_props({}, "Control", action ? "action" : "run_pause", name, "example", "");
        auto calls = draw_stock(blueprint::ControlKind::button, props, 480, Probe::commands).commands;
        REQUIRE(calls.size() == 1);
        auto& call = calls.front();
        const char* field = action ? "name" : "op";
        CHECK(call.args.at(field) == name);
        call.args[field] = "other";
        const blueprint::ControlTarget target{action ? Kind::action : Kind::run_pause, action ? name : ""};
        CHECK(stock::button_args(call, target, name == "pause").at(field) == name);
        CHECK(stock::button_args(call, {Kind::state, "other"}, false).is_null());
    }
}

TEST_CASE("component kit: state-bound slider updates ValueStore live during multi-frame drag and emits once on release") {
    HeadlessUi ui;
    EventRecorder rec;

    blueprint::Blueprint bp;
    bp.version = blueprint::kFormatVersion;
    blueprint::StateVar gain;
    gain.id = "gain";
    gain.type = blueprint::StateType::number;
    gain.min = 0.0;
    gain.max = 10.0;
    gain.default_value = 2.0;
    bp.states.push_back(gain);

    blueprint::Control slider;
    slider.id = "gain_ctrl";
    slider.kind = blueprint::ControlKind::slider;
    slider.bind = "state:gain";
    slider.title = "Gain";
    bp.controls.push_back(slider);

    cb::ValueStore values;
    values.reset(bp);
    caliper_host::BlueprintLiveHost host{&rec, nullptr, &values, nullptr, &bp};
    std::vector<cb::CommandInvocation> commands;
    host.commands = &commands;
    const caliper_host::BlueprintLook look;
    const ImRect row(0, 0, 400, 30);

    auto draw = [&] {
        const bool changed = caliper_host::draw_blueprint_control(slider, row, look, host);
        for (const auto& command : std::exchange(commands, {}))
            CHECK(caliper_host::apply_local_control(command, &values, &rec).ok);
        return changed;
    };

    // Settle one frame, then drag across multiple frames from mid-right to far-right.
    ui.frame([&] { CHECK_FALSE(draw()); });
    CHECK(values.control_value("gain_ctrl").get<double>() == doctest::Approx(2.0));

    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(260, 15);
    ui.frame([&] { draw(); });
    io.AddMouseButtonEvent(0, true);
    ui.frame([&] { CHECK(draw()); });
    const double mid = values.control_value("gain_ctrl").get<double>();
    CHECK(mid > 3.0);
    CHECK(rec.events.empty());

    io.AddMousePosEvent(380, 15);
    ui.frame([&] { CHECK(draw()); });
    const double high = values.control_value("gain_ctrl").get<double>();
    CHECK(high > mid);
    CHECK(rec.events.empty());

    io.AddMouseButtonEvent(0, false);
    ui.frame([&] { draw(); });
    ui.frame([&] { draw(); });

    int control_events = 0;
    int state_events = 0;
    double prev_recorded = -1.0;
    for (const cb::Event& e : rec.events) {
        if (e.kind == cb::EventKind::control) ++control_events;
        if (e.kind == cb::EventKind::state) {
            ++state_events;
            prev_recorded = e.fields["previous"].get<double>();
        }
    }
    CHECK(control_events == 1);
    CHECK(state_events == 1);
    CHECK(prev_recorded == doctest::Approx(2.0));
}

TEST_CASE("component kit: stock 3-D points use the normalized box without a scene backend and refit new data") {
    HeadlessUi ui(400);
    auto view = panel_view("points3d", blueprint::Primitive::points);
    caliper_host::BlueprintTextures textures;
    caliper_host::BlueprintLook look;
    view.show_title = false;
    view.data.points.three_d = true;
    auto cloud = [&](float offset, float extent) {
        auto& p = view.data.points;
        p.x.clear(); p.y.clear(); p.z.clear();
        for (int i = 0; i < 8; ++i) {
            p.x.push_back(offset + (i & 1 ? extent : 0));
            p.y.push_back(offset + (i & 2 ? extent * 2 : 0));
            p.z.push_back(offset + (i & 4 ? extent * 3 : 0));
        }
        ++view.version;
        view.fit_frames = 2;
    };
    caliper_host::BlueprintPanelFrame frame;
    auto draw = [&] {
        frame = caliper_host::draw_blueprint_panel(view, ImRect(0, 0, 640, 400), look, textures);
        const auto output = caliper_host::last_drawn_component_output();
        REQUIRE(output.has_value());
        REQUIRE_MESSAGE(output->error.ok(), output->error.message);
    };
    auto vertices = [&] {
        std::vector<ImVec2> points;
        for (auto* list : ImGui::GetDrawData()->CmdLists)
            for (const auto& vertex : list->VtxBuffer)
                if (vertex.col == look.flat_point) points.push_back(vertex.pos);
        return points;
    };
    cloud(0, 1);
    for (int i = 0; i < 3; ++i) ui.frame(draw);
    const auto before = vertices();
    REQUIRE(before.size() == 32);  // Eight square markers, each with four corners.
    for (std::size_t i = 0; i < before.size(); i += 4) {
        float x0 = before[i].x, x1 = x0, y0 = before[i].y, y1 = y0;
        for (int k = 1; k < 4; ++k) {
            x0 = std::min(x0, before[i + k].x); x1 = std::max(x1, before[i + k].x);
            y0 = std::min(y0, before[i + k].y); y1 = std::max(y1, before[i + k].y);
        }
        CHECK(x1 - x0 == doctest::Approx(y1 - y0).epsilon(0.0001));
        for (int k = 0; k < 4; ++k) {
            CHECK((before[i + k].x == x0 || before[i + k].x == x1));
            CHECK((before[i + k].y == y0 || before[i + k].y == y1));
        }
    }
    // The prior App/Web view uses ImPlot3D's initial quaternion and 84% box fill.
    auto rotate = [](double x, double y, double z) {
        const double qx = -0.513269, qy = -0.212596, qz = -0.318184, w = 0.76819;
        const double ux = qy * z - qz * y, uy = qz * x - qx * z, uz = qx * y - qy * x;
        return ImVec2(static_cast<float>(x + 2 * (w * ux + qy * uz - qz * uy)),
                      static_cast<float>(y + 2 * (w * uy + qz * ux - qx * uz)));
    };
    float mx = 0, my = 0;
    for (int i = 0; i < 8; ++i) {
        const auto q = rotate(i & 1 ? 0.5 : -0.5, i & 2 ? 0.5 : -0.5, i & 4 ? 0.5 : -0.5);
        mx = std::max(mx, std::abs(q.x)); my = std::max(my, std::abs(q.y));
    }
    const float want = std::min(0.84f * frame.content.GetWidth() / (2 * mx),
                                0.84f * frame.content.GetHeight() / (2 * my));
    // The native reference also retains ImPlot3D's inset around the normalized box.
    const ImVec2 padding = ImPlot3DStyle().PlotPadding;
    const float scale = want * std::min(frame.content.GetWidth() - 2 * padding.x,
                                        frame.content.GetHeight() - 2 * padding.y) /
                                std::min(frame.content.GetWidth(), frame.content.GetHeight());
    for (int i = 0; i < 8; ++i) {
        const double h = 0.5 / 1.04;
        const auto q = rotate(i & 1 ? h : -h, i & 2 ? h : -h, i & 4 ? h : -h);
        const ImVec2 want(frame.content.GetCenter().x + q.x * scale, frame.content.GetCenter().y - q.y * scale);
        bool found = false;
        for (std::size_t j = 0; j < before.size(); j += 4) {
            ImVec2 center(0, 0);
            for (int k = 0; k < 4; ++k) { center.x += before[j + k].x / 4; center.y += before[j + k].y / 4; }
            if (std::abs(center.x - want.x) < 0.5 && std::abs(center.y - want.y) < 0.5) found = true;
        }
        CHECK(found);
    }
    cloud(1000, 40);
    for (int i = 0; i < 3; ++i) ui.frame(draw);
    const auto after = vertices();
    REQUIRE(after.size() == before.size());
    for (std::size_t i = 0; i < before.size(); ++i) {
        CHECK(after[i].x == doctest::Approx(before[i].x).epsilon(0.0001));
        CHECK(after[i].y == doctest::Approx(before[i].y).epsilon(0.0001));
    }
}

TEST_CASE("component kit: a heatmap at a memory limit draws the texture of its last good frame after new data") {
    using namespace caliper_ui;
    struct Sources final : UiSceneProvider {
        std::size_t bytes = 0;
        std::size_t source_texture_memory(std::string_view) const override { return bytes; }
        BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
                                   const UiSceneOpts&, const UiCanvasInput&, const UiLookColors&) override { return {}; }
        void stage_points(std::string_view, const UiScenePoints&) override {}
        void stage_lines(std::string_view, const UiSceneLines&) override {}
        std::pair<float, float> world_to_pixels(double, double, double) const override { return {}; }
        std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
        UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
        void abort_viewport() override {}
    } sources;
    HeadlessUi ui;
    caliper_host::BlueprintTextures textures;
    auto view = panel_view("heat", blueprint::Primitive::heatmap);
    view.scene_provider = &sources;
    auto& grid = view.data.grid;
    grid.rows = grid.cols = grid.source_rows = grid.source_cols = 1;
    grid.rgba = {255, 0, 0, 255};
    auto draw = [&] {
        caliper_host::draw_blueprint_panel(view, ImRect(0, 0, 640, 200), {}, textures);
        const auto output = caliper_host::last_drawn_component_output();
        REQUIRE(output.has_value());
        return *output;
    };
    auto drawn = [&](const ImTextureData* texture) {
        for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists)
            for (const ImDrawCmd& command : list->CmdBuffer)
                if (command.TexRef._TexData == texture) return true;
        return false;
    };
    // The panel is hidden until the renderer has destroyed a texture that was released after the earlier ones.
    auto hide_until_released = [&] {
        auto last = textures.create(1, 1, grid.rgba.data());
        ImTextureData* const end = last.get();
        ui.frame([] {});
        textures.release(last);
        while (ui.ctx->UserTextures.contains(end)) ui.frame([] {});
    };

    ui.frame([&] { REQUIRE(draw().error.ok()); });
    REQUIRE(view.texture);
    ImTextureData* const shown = view.texture.get();
    REQUIRE(drawn(shown));

    textures.release(view.texture);
    grid.rgba = {0, 0, 255, 255};
    ++view.version;
    hide_until_released();

    sources.bytes = limits::kMemoryBytesMax;
    ui.frame([&] {
        const auto held = draw();
        REQUIRE(held.error.code == caliper_codes::kProgramUiOverMemory);
        REQUIRE(held.kept_last_good_frame);
    });
    REQUIRE(drawn(shown));
    REQUIRE(ui.ctx->UserTextures.contains(shown));
    CHECK(shown->Pixels[0] == 255);

    sources.bytes = 0;
    ui.frame([&] { REQUIRE(draw().error.ok()); });
    REQUIRE(drawn(view.texture.get()));
    hide_until_released();
    CHECK_FALSE(ui.ctx->UserTextures.contains(shown));
    CHECK(textures.live() == 1);
}

TEST_CASE("component kit: stock series preserves sixty-four full-length lines") {
    HeadlessUi ui;
    auto view = panel_view("full_series", blueprint::Primitive::series);
    caliper_host::BlueprintTextures textures;
    caliper_host::BlueprintLook look;
    for (int i = 0; i < 64; ++i) {
        caliper_host::SeriesLine line;
        line.name = "line_" + std::to_string(i);
        for (int j = 0; j < 8192; ++j) {
            line.x.push_back(j);
            line.y.push_back(i + std::sin(j * 0.01));
        }
        view.data.series.lines.push_back(std::move(line));
    }
    for (int frame = 0; frame < 3; ++frame) ui.frame([&] {
        caliper_host::draw_blueprint_panel(view, ImRect(0, 0, 640, 200), look, textures);
        const auto output = caliper_host::last_drawn_component_output();
        REQUIRE(output.has_value());
        REQUIRE_MESSAGE(output->error.ok(), output->error.message);
        CHECK(output->memory_bytes < caliper_ui::limits::kMemoryBytesMax);
    });
}

TEST_CASE("component kit: stock plots dispatch shift selections and clear clicks") {
    const auto verify = [](blueprint::Primitive primitive, bool expand_on_click) {
        CAPTURE(static_cast<int>(primitive));
        CAPTURE(expand_on_click);
        HeadlessUi ui;
        auto view = panel_view("selection", primitive);
        caliper_host::BlueprintSelection selection;
        caliper_host::BlueprintTextures textures;
        caliper_host::BlueprintLook look;
        view.show_title = false;
        view.selection = &selection;
        if (primitive == blueprint::Primitive::series) {
            caliper_host::SeriesLine line;
            line.name = "line";
            line.x = {0, 1, 2};
            line.y = {0, 1, 2};
            view.data.series.lines.push_back(line);
        } else {
            view.data.points.x = {0, 1, 2};
            view.data.points.y = {0, 1, 2};
        }
        float panel_width = expand_on_click ? 480.0f : 640.0f;
        ImRect content;
        auto draw = [&] {
            content = caliper_host::draw_blueprint_panel(view, ImRect(0, 0, panel_width, 200), look, textures).content;
            const auto output = caliper_host::last_drawn_component_output();
            REQUIRE(output.has_value());
            REQUIRE_MESSAGE(output->error.ok(), output->error.message);
        };
        ui.frame(draw);
        ui.frame(draw);
        auto& io = ImGui::GetIO();
        io.AddMousePosEvent(180, 80);
        io.AddKeyEvent(ImGuiMod_Shift, true);
        ui.frame(draw);
        io.AddMouseButtonEvent(0, true);
        ui.frame(draw);
        io.AddMousePosEvent(400, 130);
        ui.frame(draw);
        io.AddMouseButtonEvent(0, false);
        ui.frame(draw);
        ui.frame(draw);
        CHECK(selection.panel == view.data.id);
        CHECK(selection.x1 > selection.x0);
        CHECK(selection.kind == (primitive == blueprint::Primitive::series
            ? caliper_host::BlueprintSelection::Kind::range : caliper_host::BlueprintSelection::Kind::points));
        if (primitive == blueprint::Primitive::points) CHECK(selection.y1 > selection.y0);
        // A separate shift-click clears the selection through the same dispatcher.
        for (int i = 0; i < 25; ++i) ui.frame(draw);
        const ImVec2 expanded_point(550, 130);
        if (expand_on_click) {
            REQUIRE_FALSE(content.Contains(expanded_point));
            io.AddMousePosEvent(expanded_point.x, expanded_point.y);
            ui.frame(draw);
            panel_width = 640.0f;
        }
        io.AddMouseButtonEvent(0, true);
        ui.frame(draw);
        if (expand_on_click) REQUIRE(content.Contains(expanded_point));
        io.AddMouseButtonEvent(0, false);
        ui.frame(draw);
        CHECK(selection.empty());
    };
    for (const auto primitive : {blueprint::Primitive::series, blueprint::Primitive::points}) {
        verify(primitive, false);
        verify(primitive, true);
    }
}

namespace {

// Observe the names the shipped scripts actually read. The pieces also run on
// their own, where missing properties would silently select example values.
struct PanelProbe : caliper_ui::test::Backend {
    caliper_ui::UiVm vm;
    std::string source_id;
    std::string tip;
    int columns = 0;
    std::size_t bins = 0;
    std::vector<caliper_ui::UiTableHeaderSwatch> swatches;
    std::pair<double, double> mouse = {2, 4};

    explicit PanelProbe(blueprint::Primitive kind) {
        const auto* piece = caliper_host::find_library_ui_component(caliper_host::panel_component_name(kind));
        REQUIRE(piece);
        const auto script = "local panel = (function()\n" + piece->ui_source + R"(
            end)()
            local function observe(record: { [string]: any }): (any, () -> ())
                local seen: { [string]: boolean } = {}
                local proxy = setmetatable({}, { __index = function(_: any, name: string): any
                    assert(record[name] ~= nil, "missing property " .. name)
                    seen[name] = true
                    return record[name]
                end })
                return proxy, function()
                    for name in pairs(record) do assert(seen[name], "unused property " .. name) end
                end
            end
            return { draw = function(ctx: UiContext)
                local fields: { [string]: any } = {}
                local checks: { () -> () } = {}
                for key, value in pairs(assert(ctx.props)) do
                    if key == "lines" or key == "swatches" then
                        fields[key] = {}
                        for i, record in ipairs(value) do
                            local proxy, check = observe(record)
                            fields[key][i] = proxy
                            table.insert(checks, check)
                        end
                    else
                        fields[key] = value
                    end
                end
                local props, check = observe(fields)
                local input = table.clone(ctx)
                input.props = props
                panel.draw(input)
                check()
                for _, verify in ipairs(checks) do verify() end
            end }
        )";
        REQUIRE_MESSAGE(vm.load(script), vm.diagnostic().message);
    }

    caliper_ui::UiFrameResult draw(const caliper_ui::UiFrameInput& input) {
        auto result = vm.frame(input, *this);
        REQUIRE_MESSAGE(result.error.ok(), result.error.message);
        return result;
    }

    bool plot_begin(std::string_view, const caliper_ui::UiPlotOptions&) override { return true; }
    bool plot_hovered() override { return true; }
    std::pair<double, double> plot_mouse_pos() override { return mouse; }
    std::pair<float, float> plot_to_pixels(double x, double y) override { return {float(x), float(y)}; }
    void tooltip(std::string_view text) override { tip = text; }
    void plot_bars(std::string_view, const double*, const double*, std::size_t count,
                   const caliper_ui::UiPlotSpec&) override { bins = count; }
    caliper_ui::UiSourceMarkPick canvas_image_source(float, float, float, float,
                                                     const caliper_ui::UiSourceImageRequest& request) override {
        source_id = request.source.source_id;
        return {};
    }
    bool begin_table(std::string_view, int count, const caliper_ui::UiTableOptions&) override {
        columns = count;
        return true;
    }
    void table_headers_row_swatches(const std::vector<caliper_ui::UiTableHeaderSwatch>& header) override {
        swatches = header;
    }
    void table_source_rows(const caliper_ui::UiTableSourceRows& rows) override { source_id = rows.source.source_id; }
};

void probe_panel(caliper_host::BlueprintPanelView& view,
                 const std::function<void(PanelProbe&, caliper_ui::UiFrameInput&)>& check) {
    HeadlessUi ui;
    caliper_host::BlueprintTextures textures;
    ui.frame([&] {
        auto panel = caliper_host::stock_panel_input(view, ImRect(0, 0, 640, 200), {}, textures, true);
        REQUIRE(panel);
        PanelProbe probe(view.data.primitive);
        check(probe, panel->frame);
    });
    if (view.texture) textures.release(view.texture);
}

}  // namespace

TEST_CASE("stock panel properties reach the histogram bins") {
    auto view = panel_view("histogram", blueprint::Primitive::histogram);
    view.data.histogram.lo = 0;
    view.data.histogram.hi = 2;
    view.data.histogram.counts = {2, 4};
    probe_panel(view, [](PanelProbe& probe, auto& input) {
        probe.draw(input);
        CHECK(probe.bins == 2);
    });
}

TEST_CASE("stock image and heatmap use the grid of the panel") {
    for (auto kind : {blueprint::Primitive::image, blueprint::Primitive::heatmap}) {
        auto view = panel_view("pixels", kind);
        auto& grid = view.data.grid;
        grid.rows = grid.source_rows = 1;
        grid.cols = grid.source_cols = 2;
        grid.rgba.resize(8);
        grid.values = {0, 1};
        probe_panel(view, [](PanelProbe& probe, auto& input) {
            probe.draw(input);
            CHECK(probe.source_id == "pixels.grid");
        });
    }
}

TEST_CASE("stock table swatches and row source share the visible column indices") {
    auto view = panel_view("scores", blueprint::Primitive::table);
    caliper_host::BlueprintColorKey key;
    key.index("value");
    view.key = &key;
    auto& table = view.data.table;
    table.columns = {"name", "value"};
    table.numeric = {false, true};
    table.cells = {{"first", "10"}};
    const int limit = caliper_host::kStockTableColumns;
    table.columns.resize(limit + 1, "other");
    probe_panel(view, [limit](PanelProbe& probe, auto& input) {
        REQUIRE(input.props.at("columns").size() == limit);
        // Supply the script with one extra column to exercise its own cap.
        input.props["columns"].push_back("extra");
        probe.draw(input);
        CHECK(probe.columns == limit);
        CHECK(probe.source_id == "scores.rows");
        REQUIRE(probe.swatches.size() == 1);
        CHECK(probe.swatches.front().col_0based == 1);
        CHECK(probe.swatches.front().right_aligned);
    });
}

TEST_CASE("stock text and scene scripts use the host properties") {
    blueprint::Panel panel;
    panel.options.bound_text.emplace().format = "Label";
    auto text = panel_view("label", blueprint::Primitive::text);
    text.blueprint_panel = &panel;
    text.data.text.bound = true;
    probe_panel(text, [](PanelProbe& probe, auto& input) { probe.draw(input); });
    auto scene = panel_view("cloud", blueprint::Primitive::scene);
    probe_panel(scene, [](PanelProbe& probe, auto& input) { probe.draw(input); });
}

TEST_CASE("stock series and points return plot coordinates to the panel that owns the selection") {
    using Selection = caliper_host::BlueprintSelection;
    for (auto kind : {blueprint::Primitive::series, blueprint::Primitive::points}) {
        auto view = panel_view("plot", kind);
        const bool series = kind == blueprint::Primitive::series;
        Selection sel;
        sel.kind = series ? Selection::Kind::range : Selection::Kind::points;
        sel.panel = view.data.id;
        view.selection = &sel;
        if (series) {
            auto& line = view.data.series.lines.emplace_back();
            line.name = "signal";
            line.x = {2, 12};
            line.y = {4, 24};
        } else {
            view.data.points.x = {2, 12};
            view.data.points.y = {4, 24};
        }
        probe_panel(view, [&](PanelProbe& probe, auto& input) {
            auto& props = input.props;
            if (!series) {
                // The native host supplies these optional bounds for 3-D clients.
                CHECK(props.erase("z_min") == 1);
                CHECK(props.erase("z_max") == 1);
            }
            props["shift_down"] = true;
            props["hover_content"] = true;
            props["mouse_left_clicked"] = true;
            props["mouse_left_down"] = true;
            probe.draw(input);
            if (series) {
                CHECK(probe.tip.find(props.at("x_name").template get<std::string>() + " ") == 0);
                CHECK(probe.tip.find("signal ") != std::string::npos);
                // Without the host label, the standalone tooltip must agree.
                caliper_ui::UiVm standalone;
                const auto* piece = caliper_host::find_library_ui_component(caliper_host::panel_component_name(kind));
                REQUIRE(piece);
                REQUIRE(standalone.load(piece->ui_source));
                auto no_label = input;
                no_label.props.erase("x_name");
                const auto tip = probe.tip;
                probe.tip.clear();
                REQUIRE(standalone.frame(no_label, probe).error.ok());
                CHECK(probe.tip == tip);
            }
            props["mouse_left_clicked"] = false;
            props["mouse_left_down"] = false;
            probe.mouse = {12, 24};
            const auto release = probe.draw(input);
            REQUIRE(release.commands.size() == 1);
            sel = {};
            caliper_host::apply_panel_selection(sel, view.data.id, release.commands.front());
            CHECK(sel.kind == (series ? Selection::Kind::range : Selection::Kind::points));
            CHECK(sel.panel == view.data.id);
            CHECK(sel.x0 == 2);
            CHECK(sel.x1 == 12);
            if (!series) {
                CHECK(sel.y0 == 4);
                CHECK(sel.y1 == 24);
            }
        });
    }
}

TEST_CASE("stock plots read the pointer properties supplied by the panel host") {
    HeadlessUi ui;
    caliper_ui::UiPanelHost host;
    host.set_piece("pointer", "pointer", R"(
        return { draw = function(ctx: UiContext)
            cmd.run("kit.panel_selection", assert(ctx.props))
        end }
    )");
    caliper_ui::UiFrameInput input;
    input.panel_id = "pointer";
    input.width = 640;
    input.height = 200;
    input.props = json::object();
    json fields;
    auto draw = [&] {
        const auto output = host.draw({0, 0}, {640, 200}, input, caliper_host::component_ui_look({}), true);
        REQUIRE_MESSAGE(output.error.ok(), output.error.message);
        REQUIRE(output.commands.size() == 1);
        fields = output.commands.front().args;
    };
    ui.frame(draw);
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(180, 80);
    io.AddKeyEvent(ImGuiMod_Shift, true);
    ui.frame(draw);
    io.AddMouseButtonEvent(0, true);
    ui.frame(draw);
    // The host in ui_piece_frame.cpp owns the pointer and modifiers. Both
    // shipped plots must read its four fields for a shift press.
    REQUIRE(fields.size() == 4);
    for (const auto& field : fields) CHECK(field == true);
    for (auto kind : {blueprint::Primitive::series, blueprint::Primitive::points}) {
        auto view = panel_view("plot", kind);
        caliper_host::BlueprintSelection sel;
        sel.kind = kind == blueprint::Primitive::series ? caliper_host::BlueprintSelection::Kind::range
                                                       : caliper_host::BlueprintSelection::Kind::points;
        sel.panel = view.data.id;
        view.selection = &sel;
        view.data.points.x = {0, 1};
        view.data.points.y = {0, 1};
        view.data.series.lines.emplace_back().name = "line";
        view.data.series.lines.front().x = {0, 1};
        view.data.series.lines.front().y = {0, 1};
        caliper_host::BlueprintTextures textures;
        ui.frame([&] {
            auto panel = caliper_host::stock_panel_input(view, ImRect(0, 0, 640, 200), {}, textures, true);
            REQUIRE(panel);
            REQUIRE(panel->plot_selection);
            auto& props = panel->frame.props;
            props.erase("z_min");
            props.erase("z_max");
            props.update(fields);
            PanelProbe(kind).draw(panel->frame);
        });
    }
}

TEST_CASE("the stock table keeps measured widths and measures a header only when its width is absent") {
    struct ColumnProbe : caliper_ui::test::Backend {
        float width = 0;
        int headers = 0;

        float text_width(std::string_view, bool mono) const override {
            CHECK_FALSE(mono);
            return 12;
        }
        void table_setup_column(std::string_view, float value) override {
            ++headers;
            width = value;
        }
    };
    auto view = panel_view("table", blueprint::Primitive::table);
    view.data.table.columns = {"A"};
    view.data.table.cells = {{"a cell wider than its header"}};
    HeadlessUi ui;
    caliper_host::BlueprintTextures textures;
    ui.frame([&] {
        auto input = caliper_host::stock_panel_input(view, ImRect(0, 0, 640, 200), {}, textures, false);
        REQUIRE(input);
        const auto* piece = caliper_host::find_library_ui_component("panel_table");
        REQUIRE(piece);
        caliper_ui::UiVm vm;
        REQUIRE(vm.load(piece->ui_source));
        ColumnProbe columns;
        auto& props = input->frame.props;
        const auto measured = props.at("widths").at(0).get<float>();
        REQUIRE(vm.frame(input->frame, columns).error.ok());
        REQUIRE(columns.headers == 1);
        CHECK(columns.width == measured);
        props.erase("widths");
        REQUIRE(vm.frame(input->frame, columns).error.ok());
        REQUIRE(columns.headers == 2);
        // panel_table uses the regular header width and one rounded sum.
        CHECK(columns.width == std::round(12.0f * 1.25f + 28.0f));
        CHECK(columns.width < measured);
    });
}

TEST_SUITE("gpu") {
TEST_CASE("component kit: blueprint.check validates slider_showcase and saved instruments blueprints") {
    caliper_host::BlueprintOffscreen* canvas = blueprint_test::canvas();
    if (!canvas) return;

    caliper_host::OffscreenPanelRenderer renderer(canvas);

    // 1. Slider showcase fixture.
    {
        const std::string toml =
            read_text_file(std::string(CALIPER_TEST_FIXTURES) + "/component_kit/slider_showcase.blueprint.toml");
        const blueprint::ParseResult parsed = blueprint::parse_toml(toml);
        REQUIRE_MESSAGE(parsed.ok(), (parsed.diagnostics.empty() ? std::string() : parsed.diagnostics[0].message));

        const caliper_host::BlueprintCheckResult res = renderer.check_blueprint(parsed.blueprint, {}, 960, 480);
        REQUIRE_MESSAGE(res.ok(), res.error);
        CHECK_MESSAGE(res.runtime_errors.empty(),
                      (res.runtime_errors.empty() ? std::string() : res.runtime_errors[0]));
        CHECK_MESSAGE(res.clipped_text.empty(),
                      (res.clipped_text.empty() ? std::string() : res.clipped_text[0]));
        CHECK_MESSAGE(res.overlapping_text.empty(),
                      (res.overlapping_text.empty() ? std::string() : res.overlapping_text[0]));
        REQUIRE(res.controls.size() == parsed.blueprint.controls.size());
        CHECK(res.peak_heap_bytes > 0);
        REQUIRE(res.guard_usage.count("memory_bytes") == 1);
        CHECK(res.guard_usage.at("memory_bytes").used > 0);
        REQUIRE(res.panels.size() == 2);
        for (const auto& panel : res.panels) {
            CHECK_MESSAGE(panel.peak_heap_bytes > 0, panel.id);
            CHECK_MESSAGE(!panel.guard_usage.empty(), panel.id);
        }

        REQUIRE_FALSE(res.controls.empty());
        for (const caliper_host::ControlCheckResult& cr : res.controls) {
            CAPTURE(cr.id);
            CHECK(cr.runtime_error.empty());
            CHECK(cr.clipped_text.empty());
            CHECK(cr.overlapping_text.empty());
            CHECK(cr.kind == "slider");
        }
    }

    // 2. Saved instruments.blueprint.toml fixture (contains slider + other controls).
    {
        const std::string toml =
            read_text_file(std::string(CALIPER_BLUEPRINT_FIXTURES) + "/instruments.blueprint.toml");
        const blueprint::ParseResult parsed = blueprint::parse_toml(toml);
        REQUIRE_MESSAGE(parsed.ok(), (parsed.diagnostics.empty() ? std::string() : parsed.diagnostics[0].message));

        const caliper_host::BlueprintCheckResult res = renderer.check_blueprint(parsed.blueprint, {}, 960, 640);
        REQUIRE_MESSAGE(res.ok(), res.error);
        CHECK_MESSAGE(res.runtime_errors.empty(),
                      (res.runtime_errors.empty() ? std::string() : res.runtime_errors[0]));
        CHECK_MESSAGE(res.clipped_text.empty(),
                      (res.clipped_text.empty() ? std::string() : res.clipped_text[0]));
        CHECK_MESSAGE(res.overlapping_text.empty(),
                      (res.overlapping_text.empty() ? std::string() : res.overlapping_text[0]));
        bool saw_slider = false;
        for (const caliper_host::ControlCheckResult& cr : res.controls) {
            if (cr.kind == "slider") {
                saw_slider = true;
                CHECK(cr.runtime_error.empty());
            }
        }
        CHECK(saw_slider);
    }
}

TEST_CASE("component kit: every saved blueprint across examples, tests, and docs loads, validates, and passes blueprint.check") {
    caliper_host::BlueprintOffscreen* canvas = blueprint_test::canvas();
    if (!canvas) return;

    namespace fs = std::filesystem;
    std::vector<fs::path> files;
    const std::vector<fs::path> roots = {
        fs::path(CALIPER_BLUEPRINT_FIXTURES),
        fs::path(CALIPER_TEST_FIXTURES),
        fs::path(CALIPER_GALLERY_DIR),
        fs::path(CALIPER_EXAMPLES_DIR),
        fs::path(CALIPER_EXAMPLES_DIR).parent_path() / "docs",
        fs::path(CALIPER_TEST_FIXTURES).parent_path().parent_path() / "interface" / "draw_parity" / "dashboard",
    };
    for (const fs::path& root : roots) {
        if (!fs::exists(root)) continue;
        for (const auto& entry : fs::recursive_directory_iterator(root)) {
            if (!entry.is_regular_file()) continue;
            const std::string name = entry.path().filename().string();
            constexpr std::string_view suffix = ".blueprint.toml";
            if (name == "blueprint.toml" ||
                (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0))
                files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    REQUIRE_FALSE(files.empty());

    caliper_host::OffscreenPanelRenderer renderer(canvas);
    for (const fs::path& path : files) {
        CAPTURE(path.string());
        const std::string toml = read_text_file(path.string());
        const blueprint::ParseResult parsed = blueprint::parse_toml(toml);
        REQUIRE_MESSAGE(parsed.ok(),
                        path.filename().string() << ": " <<
                            (parsed.diagnostics.empty() ? std::string() : parsed.diagnostics[0].message));

        const blueprint::ValidationReport report = blueprint::validate(caliper_ui::luau_checks(), parsed.blueprint);
        bool has_error = false;
        std::string first_err;
        for (const blueprint::Diagnostic& d : report.diagnostics) {
            if (d.severity == blueprint::Severity::error) {
                has_error = true;
                first_err = d.code + ": " + d.message;
                break;
            }
        }
        CHECK_MESSAGE(!has_error, path.filename().string() << " validate error: " << first_err);

        // Locate nearest ancestor holding a pieces/ directory so workspace pins resolve cleanly.
        std::string ws;
        for (fs::path cur = path.parent_path(); !cur.empty() && cur != cur.parent_path(); cur = cur.parent_path()) {
            if (fs::is_directory(cur / "pieces")) {
                ws = cur.string();
                break;
            }
        }
        caliper_host::set_program_workspace(ws.empty() ? std::function<std::string()>{} : [ws]() { return ws; });

        const caliper_host::BlueprintCheckResult res = renderer.check_blueprint(parsed.blueprint, {}, 1280, 720);
        CHECK_MESSAGE(res.ok(), path.filename().string() << ": " << res.error);
        CHECK_MESSAGE(res.runtime_errors.empty(),
                      path.filename().string() << ": " <<
                          (res.runtime_errors.empty() ? std::string() : res.runtime_errors[0]));
    }
    caliper_host::set_program_workspace({});
}
}  // TEST_SUITE("gpu")
