// A piece slider follows display input while its script waits at a scene call.
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_panel_host.h"

#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_theme.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#ifdef CALIPER_TEST_SLICED
namespace caliper_ui {
void set_frame_due(bool due);
}
#endif

namespace {
using namespace caliper_ui;
constexpr ImU32 handle_color = IM_COL32(247, 11, 211, 255);

void frame_due(bool due) {
#ifdef CALIPER_TEST_SLICED
    set_frame_due(due);
#else
    (void)due;
#endif
}

struct Display {
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGuiContext* context = ImGui::CreateContext();

    Display() {
        ImGui::SetCurrentContext(context);
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.DisplaySize = {680, 460};
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        sternbild::apply_style();
        auto& style = ImGui::GetStyle();
        style.Colors[ImGuiCol_SliderGrab] = ImGui::ColorConvertU32ToFloat4(handle_color);
        style.Colors[ImGuiCol_SliderGrabActive] = ImGui::ColorConvertU32ToFloat4(handle_color);
        // Square handles have exact bounds in the recorded vertex data.
        style.GrabRounding = 0;
    }

    ~Display() {
        ImGui::DestroyContext(context);
        ImGui::SetCurrentContext(previous);
    }

    void begin(ImVec2 pointer, bool down) {
        auto& io = ImGui::GetIO();
        io.AddMousePosEvent(pointer.x, pointer.y);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Slider Page", nullptr,
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
    }

    void end() {
        ImGui::End();
        ImGui::Render();
        for (auto* texture : ImGui::GetPlatformIO().Textures) {
            if (texture->Status == ImTextureStatus_WantCreate ||
                texture->Status == ImTextureStatus_WantUpdates) {
                texture->SetTexID(reinterpret_cast<ImTextureID>(texture));
                texture->SetStatus(ImTextureStatus_OK);
            } else if (texture->Status == ImTextureStatus_WantDestroy) {
                texture->SetTexID(ImTextureID_Invalid);
                texture->SetStatus(ImTextureStatus_Destroyed);
            }
        }
    }
};

// The worker waits for this call through UiPieceService. The sliced VM yields at
// its loop edge after the same call. Only release() lets either script finish.
struct SceneGate final : UiSceneProvider {
    mutable bool entered = false;
    bool released = false;

    BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
                               const UiSceneOpts&, const UiCanvasInput&, const UiLookColors&) override {
        return {true, {}};
    }
    void stage_points(std::string_view, const UiScenePoints&) override {}
    void stage_lines(std::string_view, const UiSceneLines&) override {}
    std::pair<float, float> world_to_pixels(double, double, double) const override {
        entered = true;
        frame_due(!released);
        return {released ? 1.0f : -1.0f, 0.0f};
    }
    std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
    UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
    void abort_viewport() override {}

    void release() {
        released = true;
        frame_due(false);
    }
};

using Vertex = std::tuple<float, float, float, float, ImU32>;

struct SliderPage {
    static constexpr ImVec2 body_min{24, 64};
    static constexpr ImVec2 body_max{640, 420};
    Display display;
    SceneGate scene;
    UiPanelHost host{UiPanelHost::Mode::Live};
    UiFrameInput input;
    UiLookColors look;
    ImVec2 pointer{3, 3};
    bool down = false;
    std::vector<std::int64_t> writes;
    ImRect track;
    float handle_width = 0;
    bool delay_data = false;
    bool expect_error = false;
    std::string source;
    UiFrameLimits limits;

    explicit SliderPage(bool integer = true, bool inline_value = false) {
        host.set_scene_provider(&scene);
        // Native display frames serve one scene request without a real-time wait.
        limits.quality_frame_ms = 0;
        source = R"luau(
return { draw = function(_ctx: UiContext)
    local step = cursor.get().step
    if state.get("hide") then return end
    local value = state.get("value")
    local next, changed = ui.SLIDER("Step", value or step, 1, 9)
    if state.get("count_ends") and ui.item_deactivated_after_edit() then
        state.set("ends", state.get("ends") + 1)
    end
    if changed then
        if state.get("refuse") then
            if state.get("report") then state.set("reported", true) end
        elseif value then
            state.set("value", next)
        else
            cursor.set(if state.get("adjust") then 6 else next)
        end
    end
    ui.button("Request " .. tostring(next) .. "##request")
    ui.text("Data Step " .. tostring(step))
    canvas.begin("Data", 420, 100)
    canvas.circle_filled(step * 40, 20, 4, 0xFF228844)
    canvas.line(20, 70, step * 40, 50, 0xFFCC8844, 2)
    canvas.finish()
    if state.get("hold") and scene.begin("Gate", 40, 40) then
        local ready = scene.world_to_pixels(0, 0, 0)
        while ready < 0 do ready = scene.world_to_pixels(0, 0, 0) end
        scene.finish()
        if state.get("fail") then error("draw failed") end
    end
end }
)luau";
        const auto name = source.find("SLIDER");
        source.replace(name, std::string_view("SLIDER").size(), integer ? "slider_int" : "slider");
        if (inline_value) source.insert(source.find("Step"), "##");
        host.set_piece("slider", "slider", source, limits);
        input.panel_id = "slider_panel";
        input.run = "run";
        input.cursor = {5, 1, 9, false};
        input.cursor.has_history = true;
        input.step = 5;
        input.states = {{"hold", false}, {"refuse", false}};
        // The title strip and the menu of a panel hold the mark and Stop. Thus no control covers the body under comparison.
        input.held_mark_in_chrome = true;
        input.script_menu = true;
    }

    ~SliderPage() {
        scene.release();
        host.stop();
        frame_due(false);
    }

    UiPanelDrawOutput draw() {
        display.begin(pointer, down);
        ++input.frame;
        input.bound_sources = {{"data", "data", caliper::SourceState::ready, input.step}};
        auto out = host.draw(body_min, body_max, input, look);
        display.end();
        if (!expect_error) REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        for (const auto& write : out.cursor_writes) {
            REQUIRE(write.step.has_value());
            writes.push_back(*write.step);
            if (delay_data) {
                input.page_cursor = input.cursor;
                input.page_cursor->step = *write.step;
            } else {
                input.cursor.step = *write.step;
                input.step = *write.step;
            }
        }
        for (const auto& write : out.state_writes)
            input.states[write.id] = write.value;
        return out;
    }

    template<class Ready>
    UiPanelDrawOutput until(Ready ready) {
        auto out = draw();
        while (!ready(out)) out = draw();
        return out;
    }

    UiPanelDrawOutput publish() {
        return until([](const auto& out) { return out.published; });
    }

    ImRect handle() const {
        ImRect bounds;
        bool found = false;
        for (const auto* list : ImGui::GetDrawData()->CmdLists) {
            for (const auto& vertex : list->VtxBuffer) {
                if (vertex.col != handle_color || !track.Contains(vertex.pos)) continue;
                if (!found) bounds = ImRect(vertex.pos, vertex.pos);
                else bounds.Add(vertex.pos);
                found = true;
            }
        }
        REQUIRE(found);
        return bounds;
    }

    std::vector<Vertex> picture() const {
        std::vector<Vertex> vertices;
        const ImRect body(body_min, body_max);
        for (const auto* list : ImGui::GetDrawData()->CmdLists) {
            for (const auto& vertex : list->VtxBuffer) {
                if (vertex.col == handle_color && track.Contains(vertex.pos)) continue;
                if (body.Contains(vertex.pos))
                    vertices.emplace_back(vertex.pos.x, vertex.pos.y, vertex.uv.x, vertex.uv.y, vertex.col);
            }
        }
        std::sort(vertices.begin(), vertices.end());
        return vertices;
    }

    // The number is text inside the track or to its right. Compare its
    // glyphs with those of complete draws at the old and new steps.
    std::vector<Vertex> number() const {
        std::vector<Vertex> result;
        for (const auto& vertex : picture()) {
            const auto [x, y, u, v, color] = vertex;
            if (y >= track.Min.y && y < track.Max.y && x >= track.Min.x &&
                (u != ImGui::GetFontTexUvWhitePixel().x || v != ImGui::GetFontTexUvWhitePixel().y))
                result.push_back(vertex);
        }
        REQUIRE_FALSE(result.empty());
        return result;
    }

    void prepare() {
        const auto first = publish();
        const auto slider = std::find_if(first.widgets.begin(), first.widgets.end(), [](const auto& widget) {
            return widget.label == "Step" || widget.label == "##Step";
        });
        REQUIRE(slider != first.widgets.end());
        const auto& rect = slider->rect;
        track = ImRect(rect[0], rect[1], rect[0] + rect[2], rect[1] + rect[3]);
        handle_width = handle().GetWidth();
        REQUIRE(handle_width > 0);
        pointer = handle().GetCenter();
        publish();
        down = true;
        publish();
        REQUIRE(writes.empty());
    }

    ImVec2 at(int value) const {
        // Dear ImGui reserves two pixels at both ends and half a grab at each end.
        const float first = track.Min.x + 2 + handle_width / 2;
        const float last = track.Max.x - 2 - handle_width / 2;
        return {first + (last - first) * float(value - 1) / 8, track.GetCenter().y};
    }

    void check_handle(int value) const {
        CHECK(handle().GetCenter().x == doctest::Approx(at(value).x));
    }

    void hold() {
        input.states["hold"] = true;
        const auto held = until([&](const auto&) { return scene.entered; });
        CHECK_FALSE(held.published);
        CHECK(held.kept_last_good_frame);
        CHECK((host.busy() || host.frame_suspended()));
    }
};
} // namespace

TEST_CASE("ui_piece: a slider handle follows each display input while its script waits") {
    SliderPage page;
    page.prepare();
    const auto picture = page.picture();
    page.hold();
    CHECK(page.picture() == picture);

    page.pointer = page.at(2);
    const auto left = page.draw();
    CHECK_FALSE(left.published);
    page.check_handle(2);
    CHECK(page.picture() == picture);

    page.pointer = page.at(8);
    const auto right = page.draw();
    CHECK_FALSE(right.published);
    page.check_handle(8);
    CHECK(page.picture() == picture);

    page.down = false;
    CHECK_FALSE(page.draw().published);
    page.check_handle(8);
    CHECK(page.picture() == picture);
    CHECK(page.writes.empty());

    page.scene.release();
    const auto older = page.publish();
    CHECK(older.shown_step == 5);
    page.check_handle(8);
    CHECK(page.writes.empty());

    page.publish();
    REQUIRE(page.writes.size() == 1);
    CHECK(page.writes.front() == 8);
    page.check_handle(8);
    const auto accepted = page.publish();
    CHECK(accepted.shown_step == 8);
    page.check_handle(8);
    CHECK(page.writes.size() == 1);
}

TEST_CASE("ui_piece: a slider can take a new press during a suspended draw") {
    SliderPage page;
    page.prepare();
    page.down = false;
    page.publish();
    page.hold();
    page.pointer = page.at(2);
    page.down = true;
    page.draw();
    page.check_handle(2);
    page.down = false;
    page.draw();
    page.scene.release();
    page.publish();
    page.check_handle(2);
    page.publish();
    REQUIRE(page.writes.size() == 1);
    CHECK(page.writes.front() == 2);
}

TEST_CASE("ui_piece: an older slider reply cannot move a newer handle") {
    SliderPage page(true, /*inline_value=*/true);
    page.prepare();
    page.pointer = page.at(2);
    page.hold();
    page.check_handle(2);
    page.pointer = page.at(8);
    page.draw();
    page.check_handle(8);
    page.down = false;
    page.draw();
    page.scene.release();
    page.publish();
    REQUIRE(page.writes.size() == 1);
    CHECK(page.writes.front() == 2);
    page.check_handle(8);
    page.publish();
    REQUIRE(page.writes.size() == 2);
    CHECK(page.writes.back() == 8);
    page.check_handle(8);
}

TEST_CASE("ui_piece: a slider restores its accepted handle when the script refuses its value") {
    SliderPage page;
    page.input.states["refuse"] = true;
    page.prepare();
    page.hold();
    page.pointer = page.at(8);
    page.draw();
    page.check_handle(8);
    page.down = false;
    page.draw();
    page.scene.release();
    page.publish();
    const auto refused = page.publish();
    const auto request = std::find_if(refused.widgets.begin(), refused.widgets.end(), [](const auto& widget) {
        return widget.label == "Request 8##request";
    });
    CHECK(request != refused.widgets.end());
    CHECK(refused.state_writes.empty());
    CHECK(page.writes.empty());
    page.check_handle(5);
}

TEST_CASE("ui_piece: Stop clears a slider request while its script waits") {
    SliderPage page;
    page.input.script_menu = false;   // Without a panel menu, the host draws Stop on the body.
    page.prepare();
    page.hold();
    page.pointer = page.at(8);
    page.draw();
    page.check_handle(8);
    ControlPress stop;
    stop.offer("ui:slider_panel:Stop");
    page.draw();
    REQUIRE(stop.finish());
    page.down = false;
    const auto stopped = page.draw();
    CHECK(stopped.stopped);
    CHECK(page.writes.empty());
    page.check_handle(5);
}

TEST_CASE("ui_piece: an uninterrupted slider drag preserves its cursor write sequence") {
    for (const bool integer : {true, false}) {
        CAPTURE(integer);
        SliderPage page(integer);
        page.prepare();
        page.pointer = page.at(2);
        page.publish();
        page.pointer = page.at(8);
        page.publish();
        page.down = false;
        page.publish();
        REQUIRE(page.writes.size() == 2);
        CHECK(page.writes[0] == 2);
        CHECK(page.writes[1] == 8);
    }
}

TEST_CASE("ui_piece: a page state write keeps the slider handle until the next complete draw") {
    SliderPage page;
    page.input.states["value"] = 4;
    page.prepare();
    const auto four = page.number();
    page.pointer = page.at(8);
    const auto reply = page.publish();
    REQUIRE(reply.state_writes.size() == 1);
    REQUIRE(reply.state_writes.front().id == "value");
    REQUIRE(page.input.states.at("value") == 8);
    CHECK(page.writes.empty());
    page.check_handle(8);
    CHECK(page.number() == four);

    page.down = false;
    SUBCASE("the script reads the new state") {
        page.hold();
        page.check_handle(8);
        CHECK(page.number() == four);
        page.scene.release();
        CHECK(page.publish().state_writes.empty());
        page.check_handle(8);
        CHECK(page.number() != four);
    }
    SUBCASE("the script supplies the previous value again") {
        page.input.states["value"] = 4;
        page.hold();
        page.check_handle(8);
        page.scene.release();
        CHECK(page.publish().state_writes.empty());
        page.check_handle(4);
        CHECK(page.number() == four);
    }
}

TEST_CASE("ui_piece: an unrelated state write cannot accept a refused slider edit") {
    SliderPage page;
    page.input.states["refuse"] = page.input.states["report"] = true;
    page.prepare();
    page.pointer = page.at(8);
    page.hold();
    page.check_handle(8);
    page.down = false;
    page.draw();
    page.scene.release();
    page.publish();
    CHECK(page.input.states.at("reported") == true);
    CHECK(page.writes.empty());
    page.check_handle(5);
}

TEST_CASE("ui_piece: a discarded slider edit cannot settle a newer handle") {
    SliderPage page;
    page.prepare();
    page.pointer = page.at(2);
    page.hold();
    // The suspended script read hold. Its writes now belong to an old state.
    page.input.states["hold"] = false;
    page.pointer = page.at(8);
    page.draw();
    page.down = false;
    page.draw();
    page.scene.release();
    page.publish();
    CHECK(page.writes.empty());
    page.check_handle(8);
    page.publish();
    page.check_handle(8);
    page.publish();
    CHECK(page.writes == std::vector<std::int64_t>{8});
}

TEST_CASE("ui_piece: only the handle shows the accepted step before the data reply") {
    for (const bool inline_value : {true, false}) {
        for (const bool adjust : {false, true}) {
            CAPTURE(inline_value);
            CAPTURE(adjust);
            SliderPage page(true, inline_value);
            page.input.states["adjust"] = adjust;
            page.delay_data = true;
            page.prepare();
            const auto five = page.number();
            page.pointer = page.at(8);
            page.hold();
            page.check_handle(8);
            page.down = false;
            page.draw();
            page.scene.release();
            const int accepted = adjust ? 6 : 8;
            CHECK(page.publish().shown_step == 5);
            REQUIRE(page.writes == std::vector<std::int64_t>{accepted});
            page.check_handle(accepted);
            CHECK(page.number() == five);
            CHECK(page.publish().shown_step == 5);
            page.check_handle(accepted);
            CHECK(page.number() == five);
            page.input.cursor = *page.input.page_cursor;
            page.input.page_cursor.reset();
            page.input.step = accepted;
            CHECK(page.publish().shown_step == accepted);
            page.check_handle(accepted);
            CHECK(page.number() != five);
            CHECK(page.writes.size() == 1);
        }
    }
}

TEST_CASE("ui_piece: release ends a suspended slider drag once") {
    for (const bool inline_value : {true, false}) {
        CAPTURE(inline_value);
        SliderPage page(false, inline_value);
        page.input.states["count_ends"] = true;
        page.input.states["ends"] = 0;
        page.prepare();
        page.hold();
        page.pointer = page.at(8);
        page.draw();
        page.down = false;
        page.draw();
        page.pointer = page.at(2);
        page.draw();
        page.scene.release();
        page.publish();
        page.publish();
        CHECK(page.input.states.at("ends") == 1);
        page.publish();
        CHECK(page.input.states.at("ends") == 1);
        CHECK(page.writes == std::vector<std::int64_t>{8});
    }
}

TEST_CASE("ui_piece: a pending drag cannot reach a replacement slider with the same ID") {
    SliderPage page;
    page.prepare();
    SUBCASE("the slider leaves the picture") {
        page.input.states["hide"] = true;
        page.publish();
        page.input.states["hide"] = false;
    }
    SUBCASE("the script fails") {
        page.input.states["fail"] = true;
        page.hold();
        page.pointer = page.at(8);
        page.draw();
        page.expect_error = true;
        page.scene.release();
        const auto failed = page.until([](const auto& out) { return !out.error.ok(); });
        REQUIRE(failed.error_card);
        page.expect_error = false;
        page.input.states["hold"] = false;
        page.host.set_piece("slider", "replacement", page.source, page.limits);
    }
    SUBCASE("a new piece replaces the suspended script") {
        page.hold();
        page.pointer = page.at(8);
        page.draw();
        page.scene.release();
        page.host.set_piece("slider", "replacement", page.source, page.limits);
    }
    page.pointer = page.at(2);
    page.publish();
    page.down = false;
    page.publish();
    page.check_handle(5);
    CHECK(page.writes.empty());
}
