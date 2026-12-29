// The title of a panel in its strip and in a tab: the whole step or none of it, the step of the data that the panel shows, and
// room for the controls at the right end.
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/view_header_format.h"
#include "runtime/interface_engine/ui_imgui.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/blueprint_runtime/tests/drawn_text.h"
#include "runtime/blueprint_runtime/tests/headless_draw_ui.h"

#include <compute/programs/pieces.h>
#include <core/session/history.h>
#include <core/session/run_control.h>
#include <core/session/values.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cfloat>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

using namespace caliper_host;
using namespace blueprint_test;

namespace {

// A drawn title has the whole step or none of it, and each cut text is the start of the text that it stands for. The text
// after the step gives way before the name does.
void check_title(const std::string& drawn, const std::string& name, const std::string& step, const std::string& tail,
                 bool room_for_step) {
    CAPTURE(drawn);
    const auto starts = [](const std::string& whole, std::string part) {
        part.erase(0, part.find_first_not_of(' '));
        part.erase(part.find_last_not_of(' ') + 1);
        const std::string ellipsis = "\xE2\x80\xA6";
        if (part.size() >= ellipsis.size() && part.compare(part.size() - ellipsis.size(), ellipsis.size(), ellipsis) == 0)
            part.resize(part.size() - ellipsis.size());
        return whole.compare(0, part.size(), part) == 0;
    };
    const auto at = drawn.find(step);
    CHECK((at != std::string::npos) == room_for_step);
    CHECK(starts(name, drawn.substr(0, at)));
    if (at == std::string::npos) return;
    const std::string after = drawn.substr(at + step.size());
    CHECK(starts(tail, after));
    if (!after.empty()) CHECK(drawn.find(name) == 0);
}

}  // namespace

TEST_CASE("the title of a narrow data panel shows the whole step or none") {
    HeadlessDrawUi ui;
    BlueprintPanelView view;
    view.data.id = "canvas";
    view.data.title = "Digit Canvas";
    view.data.primitive = blueprint::Primitive::text;
    view.data.info = "64 pts";
    view.live_header = true;
    auto& freshness = caliper_alive::detail::panel_header_freshness_slot();
    const auto previous = std::exchange(freshness, [](std::string_view) {
        return std::optional(caliper_alive::PanelHeaderFreshness{"step 400", "updated 12 s ago", true});
    });
    ImFont* mono = ui.look.mono ? ui.look.mono : ImGui::GetFont();
    const float step = mono->CalcTextSizeA(ui.look.mono_size, FLT_MAX, 0.0f, "step 400").x;
    const float pad = std::round(8.0f * ui.look.text_scale);
    bool cut_name = false, no_step = false, whole = false;
    for (float width = 2.0f * pad; !whole && width <= ImGui::GetIO().DisplaySize.x; width += 1.0f) {
        CAPTURE(width);
        BlueprintPanelFrame frame;
        ui.frame([&](const ImRect& area) {
            frame = draw_blueprint_panel(view, ImRect(area.Min, ImVec2(area.Min.x + width, area.Max.y)), ui.look, *ui.textures);
        });
        const auto drawn = extract_text_in_rect(ImGui::GetDrawData(), frame.header, ui.look);
        const bool room = step <= width - 2.0f * pad;
        check_title(drawn, view.data.title, "step 400", "\xC2\xB7 updated 12 s ago \xC2\xB7 64 pts", room);
        no_step = no_step || !room;
        cut_name = cut_name || (room && drawn.find(view.data.title) == std::string::npos);
        whole = drawn.find("64 pts") != std::string::npos;
    }
    CHECK(no_step);
    CHECK(cut_name);
    CHECK(whole);
    freshness = previous;
}

TEST_CASE("blueprint panel title text leaves room for Remove panel") {
    HeadlessDrawUi ui;
    BlueprintPanelView view;
    view.data.id = "evidence";
    view.data.title = "Stroke Evidence";
    view.data.info = "Evaluation";
    view.data.primitive = blueprint::Primitive::ui;
    view.ui = [](const ImRect&, const BlueprintLook&) { return true; };
    view.defer_ui_header = true;
    const auto remove_left = [](const BlueprintPanelFrame& frame) {
        return frame.header.Max.x - frame.header.GetHeight();
    };

    ui.frame([&](const ImRect& area) {
        const auto open = draw_blueprint_panel(view, area, ui.look, *ui.textures);
        const auto removable = draw_blueprint_panel(view, area, ui.look, *ui.textures, 0.0f, remove_left);
        REQUIRE(removable.header.GetHeight() > 0.0f);
        CHECK(open.header_text.Max.x == open.header.Max.x);
        CHECK(removable.header.Max.x == open.header.Max.x);
        CHECK(removable.header_text.Max.x == remove_left(removable));
        CHECK(removable.ui_header_deferred);
        CHECK(removable.content.Max.x == open.content.Max.x);
        CHECK(removable.content.Min.y == open.content.Min.y);
    });

    ui.frame([&](const ImRect& area) {
        const ImRect compact(area.Min, ImVec2(area.Min.x + 1.0f, area.Max.y));
        view.command_notice = {PanelStateKind::error, "Evaluation refused", {}};
        const auto frame = draw_blueprint_panel(view, compact, ui.look, *ui.textures, 0.0f, remove_left);
        CHECK(frame.header_text.GetWidth() == 0.0f);
        CHECK(frame.header_has_notice);
        CHECK_FALSE(frame.ui_header_deferred);
    });

    BlueprintPanelFrame notice;
    ui.frame([&](const ImRect& area) {
        notice = draw_blueprint_panel(view, area, ui.look, *ui.textures, 0.0f, remove_left);
    });
    CHECK(notice.notice.find("Evaluation refused") != std::string::npos);
    CHECK_FALSE(notice.ui_header_deferred);
    const ImRect button(ImVec2(remove_left(notice), notice.header.Min.y), notice.header.Max);
    CHECK(extract_text_in_rect(ImGui::GetDrawData(), button, ui.look).empty());

    view.show_title = false;
    ui.frame([&](const ImRect& area) {
        bool asked_about_strip = false;
        const auto tab = draw_blueprint_panel(view, area, ui.look, *ui.textures, 0.0f,
            [&](const BlueprintPanelFrame& frame) {
                asked_about_strip = true;
                return remove_left(frame);
            });
        CHECK_FALSE(asked_about_strip);
        CHECK(tab.header.GetHeight() == 0.0f);
        CHECK_FALSE(tab.header_has_notice);
    });
}

TEST_CASE("the title of a UI panel states the step of the data that it shows in each state of the run and the cursor") {
    namespace cb = caliper_builder;
    const auto panel = [](const std::string& id, const std::string& rest) {
        return "[[panel]]\nid = \"" + id + "\"\nprimitive = \"ui\"\n" + rest;
    };
    const std::string scores = "title = \"Scores\"\nbind = { values = \"scores\" }\n";
    blueprint::Blueprint bp = blueprint_test::parse(
        "caliper_blueprint = 4\n[[source]]\nid = \"scores\"\ncatalog = \"live:scores\"\n" + panel("strip", scores) +
        panel("tab", scores) + panel("other", "title = \"Other\"\n") +
        "[layout]\nsplit = \"vertical\"\nchildren = [\"strip\", { tabs = [\"tab\", \"other\"] }]\n");
    blueprint::Piece piece;
    piece.name = "scores_piece";
    piece.version = 1;
    piece.ui = blueprint::Ui{16.0};
    piece.files["ui.luau"] = "return { draw = function(_ctx: UiContext) ui.text('Ready') end }";
    piece.hash = cb::programs::piece_hash(piece);
    bp.pieces.push_back(piece);
    for (const char* panel : {"strip", "tab"}) {
        blueprint::Program program;
        program.id = std::string("program_") + panel;
        program.panel = panel;
        program.piece = blueprint::PieceRef{piece.name, piece.version, piece.hash, blueprint::PieceFrom::inline_piece};
        bp.programs.push_back(std::move(program));
    }

    struct Run final : cb::RunControl {
        std::string now;
        cb::RunState state() override {
            cb::RunState st;
            st.attached = !now.empty();
            st.state = now;
            return st;
        }
        cb::Error set_param(const std::string&, const nlohmann::json&) override { return {}; }
        cb::Error run_action(const std::string&) override { return {}; }
        cb::Error pause(cb::RunPauseOp, std::int64_t) override { return {}; }
    } run;
    struct Scores final : BlueprintPanelSource {
        std::optional<std::int64_t> step;
        caliper::SourceState state = caliper::SourceState::ready;
        std::uint64_t rev = 1;
        cb::PanelData resolve(const blueprint::Blueprint&, std::string_view panel) override {
            auto out = blueprint_test::data({}, blueprint::Primitive::ui, std::string(panel));
            out.sources = {{"scores", "values", state, step}};
            out.generation = rev;
            return out;
        }
        std::uint64_t revision() const override { return rev; }
    } source;
    cb::StepHistory history(8);
    history.configure(bp);
    for (const std::int64_t step : {10, 30}) {
        const auto value = cb::TensorData::allocate(cb::DType::f32, {1});
        REQUIRE(value.error.ok());
        history.append_view("live:scores", step, value.tensor);
    }
    cb::ValueStore values;
    values.reset(bp);

    HeadlessDrawUi ui;
    BlueprintRuntime rt(*ui.textures, /*live_pieces=*/true);
    rt.set_source(&source);
    rt.set_instruments(nullptr, &run);
    rt.set_instrument_state(&values, &history);
    rt.set_blueprint(bp);
    const auto show = [&](const char* state, std::optional<std::int64_t> held, std::optional<std::int64_t> step) {
        run.now = state;
        cb::CursorState cursor = history.cursor();
        cursor.live = !held;
        if (held) cursor.step = *held;
        history.set_cursor(cursor);
        source.step = step;
        ++source.rev;
    };
    float page_width = ImGui::GetIO().DisplaySize.x;
    // The text of the title strip and of the tab bar after a draw that `ready` accepts. The strip of a held script shows its
    // time and Stop in place of the step, and each draw can be held on a slow computer. Thus its script must be complete.
    const auto titles = [&](const auto& ready) {
        for (;;) {
            ui.frame([&](const ImRect& area) {
                rt.draw(ImRect(area.Min, ImVec2(area.Min.x + page_width, area.Max.y)), ui.look);
            });
            bool done = true;
            for (const char* panel : {"strip", "tab"}) {
                const auto out = rt.ui_panel_output(panel);
                REQUIRE((!out || out->error.ok()));
                done = done && out && ready(panel, *out) && !(panel == std::string_view("strip") && out->running);
            }
            if (done) break;
            std::this_thread::yield();
        }
        const auto* data = ImGui::GetDrawData();
        const auto& links = rt.last_draw_links();
        const ImRect panel = links.panel_rects.at("strip"), content = links.panel_content_rects.at("strip");
        const auto& bar = rt.layout().tabs.front().bar;
        return std::pair{extract_text_in_rect(data, ImRect(panel.Min, ImVec2(panel.Max.x, content.Min.y)), ui.look),
                         extract_text_in_rect(data, ImRect(ImVec2(bar.x, bar.y), ImVec2(bar.right(), bar.bottom())), ui.look)};
    };
    const auto shows = [&](std::optional<std::int64_t> step) {
        return titles([step](const std::string&, const auto& out) {
            return (out.published || out.kept_last_good_frame) && out.source_gate.complete() && out.shown_step == step;
        });
    };
    const auto has = [](const std::string& text, const char* part) { return text.find(part) != std::string::npos; };

    // No data of a step, thus no step in the title.
    show("", {}, {});
    auto text = shows({});
    CHECK(has(text.first, "Scores"));
    CHECK_FALSE(has(text.first, "step"));
    CHECK_FALSE(has(text.second, "step"));
    for (const char* state : {"running", "finished"}) {
        CAPTURE(state);
        show(state, {}, 30);
        text = shows(30);
        CHECK(has(text.first, "step 30"));
        CHECK(has(text.second, "step 30"));
        show(state, 10, 10);
        text = shows(10);
        CHECK(has(text.first, "step 10"));
        CHECK(has(text.second, "step 10"));
        // The cursor moves and the data of its step is not here yet. The titles keep the step of the kept frame, and the
        // strip marks it as another step than the step of the cursor.
        show(state, 30, {});
        source.state = caliper::SourceState::pending;
        std::map<std::string, std::uint64_t> drawn;
        for (const char* panel : {"strip", "tab"}) drawn[panel] = rt.ui_panel_output(panel)->frames;
        text = titles([&](const std::string& panel, const auto& out) { return out.frames > drawn.at(panel) + 1; });
        CHECK_FALSE(rt.data_step("strip"));
        CHECK(has(text.first, "Step 10"));
        CHECK_FALSE(has(text.first, "30"));
        CHECK(has(text.second, "step 10"));
        CHECK_FALSE(has(text.second, "30"));
        source.state = caliper::SourceState::ready;
    }

    // In a narrow page each title shows the whole step or none.
    show("finished", {}, 30);
    ImFont* mono = ui.look.mono ? ui.look.mono : ImGui::GetFont();
    const float step = mono->CalcTextSizeA(ui.look.mono_size, FLT_MAX, 0.0f, "step 30").x;
    const float pad = std::round(8.0f * ui.look.text_scale);
    for (page_width = 220.0f; page_width > step; page_width -= 1.0f) {
        CAPTURE(page_width);
        text = shows(30);
        check_title(text.first, "Scores", "step 30", "",
                    step <= rt.last_draw_links().panel_rects.at("strip").GetWidth() - 2.0f * pad);
        check_title(text.second, "Scores Other", "step 30", "", has(text.second, "step 30"));
    }
    rt.set_instruments(nullptr, nullptr);
    rt.set_instrument_state(nullptr, nullptr);
}

TEST_CASE("native held titles preserve the complete shown step in a compact strip") {
    HeadlessDrawUi ui;
    BlueprintPanelView view;
    view.data.id = "evidence";
    view.data.title = "Stroke Evidence With A Long Title";
    view.data.primitive = blueprint::Primitive::ui;
    view.defer_ui_header = true;
    view.ui = [](const ImRect&, const BlueprintLook&) { return true; };

    caliper_ui::UiPanelDrawOutput out;
    out.held_mark = true;
    out.kept_last_good_frame = true;
    out.shown_step = 19;
    out.held_stage = {caliper::LoadStageId::frame, "Previous"};

    enum class Width { title_competes, step_only, step_cannot_fit };
    auto draw = [&](Width width) {
        BlueprintPanelFrame frame;
        ui.frame([&](const ImRect& area) {
            const auto& look = ui.look;
            ImFont* mono = look.mono ? look.mono : ImGui::GetFont();
            const float step_w = mono->CalcTextSizeA(look.mono_size, std::numeric_limits<float>::max(), 0.0f, "Step 19").x;
            const float pad = std::round(8.0f * look.text_scale);
            const float dot = std::round(3.0f * look.text_scale);
            const float strip = blueprint_panel_strip_height(look, true, area.GetHeight());
            float room = step_w + 4.0f * pad + 2.0f * dot + std::round(14.0f * look.text_scale);
            if (width == Width::step_only) room = step_w + pad;
            if (width == Width::step_cannot_fit) room = step_w - pad;
            const ImRect compact(area.Min, ImVec2(area.Min.x + room + strip, area.Max.y));
            frame = draw_blueprint_panel(view, compact, look, *ui.textures, 0.0f,
                [](const BlueprintPanelFrame& panel) { return panel.header.Max.x - panel.header.GetHeight(); });
            REQUIRE(frame.ui_header_deferred);
            draw_blueprint_held_title(ImGui::GetWindowDrawList(), frame.header_text, view.data.title, out, look);
        });
        const auto* data = ImGui::GetDrawData();
        const ImRect control(ImVec2(frame.header_text.Max.x, frame.header.Min.y), frame.header.Max);
        CHECK(extract_text_in_rect(data, control, ui.look).empty());
        return extract_text_in_rect(data, frame.header_text, ui.look);
    };

    const auto compact = draw(Width::title_competes);
    CHECK(compact.find("Step 19") != std::string::npos);
    CHECK(compact.find(view.data.title) == std::string::npos);
    CHECK(compact.find("Previous") == std::string::npos);

    CHECK(draw(Width::step_only).find("Step 19") != std::string::npos);
    CHECK(draw(Width::step_cannot_fit).find("Step") == std::string::npos);

    out.kept_last_good_frame = false;
    CHECK(draw(Width::title_competes).find("Step") == std::string::npos);
    out.kept_last_good_frame = true;
    out.shown_step.reset();
    CHECK(draw(Width::title_competes).find("Step") == std::string::npos);
}
