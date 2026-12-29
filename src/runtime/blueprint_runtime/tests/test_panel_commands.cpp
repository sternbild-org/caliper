// The commands that the piece of a panel sends: the notice of a refusal, and the state that a window asked for and has not
// received yet.
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/interface_engine/luau_checks.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_source.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_workspace.h"
#include "runtime/blueprint_runtime/tests/inline_ui_piece.h"

#include <core/blueprint/format.h>
#include <core/commands/command.h>
#include <core/session/run_control.h>
#include <core/session/session.h>
#include <core/session/values.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace blueprint_test;
using caliper_host::BlueprintRuntime;

namespace {

// A run that accepts every evaluation, as a live script does, and keeps the last one it got.
struct EvalRun final : caliper_builder::RunControl {
    caliper_builder::RunState st;
    std::vector<nlohmann::json> asked;
    EvalRun() {
        st.attached = true;
        st.state = "running";
        st.step = 10;
    }
    caliper_builder::RunState state() override { return st; }
    caliper_builder::Error set_param(const std::string&, const nlohmann::json&) override { return {}; }
    caliper_builder::Error run_action(const std::string&) override { return {}; }
    caliper_builder::Error pause(caliper_builder::RunPauseOp, std::int64_t) override { return {}; }
    caliper_builder::CommandOutput interpret(const std::string&, const nlohmann::json& params, std::uint32_t) override {
        asked.push_back(params);
        return caliper_builder::CommandOutput::ok(
            {{"request_id", asked.size()}, {"pending", true}, {"result", nullptr}});
    }
};

class ReplyLiveSource final : public caliper_builder::CatalogDataSource {
public:
    void set(const std::string& id, std::vector<float> values) {
        auto res = caliper_builder::TensorData::allocate(caliper_builder::DType::f32,
                                                         {1, static_cast<std::int64_t>(values.size())});
        REQUIRE(res.error.ok());
        std::memcpy(res.tensor.mutable_data(), values.data(), values.size() * sizeof(float));
        tensors_[id] = std::move(res.tensor);
        ++gen_;
    }
    std::uint64_t generation(const std::string& id) override { return tensors_.count(id) ? gen_ : 0; }
    caliper_builder::ServedData read(const std::string& id, const caliper_builder::ServedRequest&) override {
        caliper_builder::ServedData out;
        if (const auto it = tensors_.find(id); it != tensors_.end()) {
            out.generation = gen_;
            out.tabular = false;
            out.tensor = it->second;
            return out;
        }
        out.error = caliper_builder::Error("resolve.unavailable", "Live source " + id + " is empty.");
        return out;
    }

private:
    std::uint64_t gen_ = 1;
    std::map<std::string, caliper_builder::TensorData> tensors_;
};

}  // namespace

TEST_CASE("a piece's refused command shows in its panel's notice until a later command of the panel succeeds") {
    // The piece asks once for each value of the state "ask": 1 asks for 5,001 rows of scores, 2 for 5 rows,
    // 3 reads a panel that does not exist. It shows the tag of the reply it reads in the state "shown".
    const std::string ui_src = R"luau(
--!strict
local sent = 0
return {
    draw = function(_ctx: UiContext): ()
        local ask = state.get("ask") or 0
        if ask ~= sent then
            sent = ask
            if ask == 1 then
                local dx: { number } = {}
                local dy: { number } = {}
                for i = 1, 50 do dx[i] = i end
                for i = 1, 100 do dy[i] = i end
                cmd.run("run.eval", { shape = { 1, 1, 2, 2 }, values = { 0, 0, 0, 0 }, reply = "scores", tag = 1,
                                      expand = { affine = { dx = dx, dy = dy, angles = { 0 }, fill = 0 } } })
            elseif ask == 2 then
                cmd.run("run.eval", { shape = { 1, 1, 2, 2 }, values = { 0, 0, 0, 0 }, reply = "scores", tag = 7,
                                      expand = { affine = { dx = { 0, 1 }, dy = { 0, 1 }, angles = { 0 }, fill = 0 } } })
            elseif ask == 3 then
                cmd.run("panel.data", { panel = "nowhere" })
            end
        end
        local reply = sources.tensor("reply")
        if reply then
            state.set("shown", reply.values[1])
            ui.text("tag " .. tostring(reply.values[1]))
        else
            ui.text("no reply")
        end
    end,
}
)luau";
    const blueprint::Piece piece = make_inline_ui_piece("eval_asker", ui_src);
    const std::string ws = fresh_dir("piece-command-notice");
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), ws, {});
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    std::unique_ptr<caliper_builder::Session> ses = std::move(opened.session);
    EvalRun run;
    ses->set_run_control(&run);
    auto live = std::make_shared<ReplyLiveSource>();
    ses->data_sources().set(caliper_builder::CatalogKind::live, live);

    blueprint::Blueprint bp = parse(R"(caliper_blueprint = 4
[[state]]
id = "ask"
type = "number"
default = 0.0
min = 0.0
max = 10.0

[[state]]
id = "shown"
type = "number"
default = 0.0
min = 0.0
max = 100.0

[[source]]
id = "reply"
catalog = "live:eval.reply"

[[panel]]
id = "eval"
primitive = "ui"
title = "Evaluation"
bind = { reply = "reply" }
)");
    bp.pieces.push_back(piece);
    blueprint::Program prog;
    prog.id = "p_eval";
    prog.panel = "eval";
    prog.piece = blueprint::PieceRef{piece.name, piece.version, piece.hash, blueprint::PieceFrom::inline_piece};
    bp.programs.push_back(prog);
    ok(*ses, "blueprint.new");
    ok(*ses, "blueprint.set_text", {{"text", blueprint::to_toml(bp)}});

    ImGuiContext* ctx = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(1600.0f, 400.0f);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* font_px = nullptr;
    int font_w = 0, font_h = 0;
    io.Fonts->GetTexDataAsRGBA32(&font_px, &font_w, &font_h);

    caliper_host::BlueprintTextures textures;
    caliper_host::SessionPanelSource source(*ses);
    BlueprintRuntime rt(textures);
    rt.set_source(&source);
    rt.set_instruments(&ses->events(), ses->run_control());
    rt.set_instrument_state(&ses->values(), &ses->history());
    rt.set_blueprint(ses->open_blueprint()->blueprint);

    // One frame, then the piece's commands go through the queue as the page sends them, and their results
    // come back to the runtime on this thread.
    auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(1600.0f, 400.0f));
        ImGui::Begin("##notice_test", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        rt.draw(ImRect(ImVec2(0.0f, 0.0f), ImVec2(1600.0f, 400.0f)), caliper_host::BlueprintLook{});
        ImGui::End();
        ImGui::Render();
        for (auto& uc : rt.take_ui_commands()) {
            caliper_builder::CommandInvocation inv;
            inv.name = uc.command.name;
            inv.args = uc.command.args;
            inv.origin = caliper_builder::CommandOrigin::agent;
            inv.client = "piece";
            inv.source_panel = uc.panel_id;
            const std::uint64_t generation = rt.blueprint_generation();
            auto result = ses->queue().submit(std::move(inv));
            ses->queue().drain();
            rt.note_command_result(uc.panel_id, uc.command.name, result.get(), generation);
        }
    };
    auto set_state = [&](const char* id, double value) {
        ok(*ses, "state.set", {{"id", id}, {"value", value}});
    };
    blueprint::Reference shown;
    shown.kind = blueprint::Reference::Kind::state;
    shown.target = "shown";

    frame();
    frame();
    CHECK(rt.panel_notice("eval").empty());

    // Too many rows: the builder refuses, and the panel says so with both numbers, frame after frame.
    set_state("ask", 1);
    frame();
    frame();
    CHECK(run.asked.empty());
    const std::string refused = "run.eval was refused  This evaluation asks for 5,001 rows. The limit is 4,096.";
    CHECK(rt.panel_notice("eval") == refused);
    frame();
    CHECK(rt.panel_notice("eval") == refused);
    const auto drawn = rt.ui_panel_output("eval");
    REQUIRE(drawn.has_value());
    CHECK_FALSE(drawn->error_card);

    // A valid request succeeds: the notice goes, and the piece draws the reply of tag 7.
    set_state("ask", 2);
    frame();
    REQUIRE(run.asked.size() == 1);
    CHECK(run.asked.back()["tag"] == 7);
    live->set("live:eval.reply", {7.0f, 10.0f, -0.1f, -2.4f});
    frame();
    frame();
    CHECK(rt.panel_notice("eval").empty());
    CHECK(ses->values().value(shown) == doctest::Approx(7.0));

    // Any refused command of the panel shows the same way.
    set_state("ask", 3);
    frame();
    frame();
    CHECK(rt.panel_notice("eval").rfind("panel.data was refused  ", 0) == 0);

    ses->set_run_control(nullptr);
    ImGui::DestroyContext(ctx);
}

TEST_CASE("own commands: a window keeps the state that it asked for until a frame includes the command") {
    // The state "mode" is the input of the test. The piece writes "steady" in each draw, as a piece with results does.
    const blueprint::Piece piece = make_inline_ui_piece("own_states", R"luau(
--!strict
local turns = 0
return {
    draw = function(_ctx: UiContext): ()
        local mode = state.get("mode")
        local level = state.get("level")
        if mode ~= 3 then
            state.set("steady", 1)
        end
        state.set("kept", state.get("kept"))
        if mode == 1 then
            state.set("level", 0.25)
            state.set("level", 0.75)
            state.set("level", "wrong")
        elseif mode == 2 then
            turns += 1
            state.set("level", if turns == 1 then 1 else 0)
        end
        -- The blueprint has no such state, thus this write only shows the test what the piece reads.
        state.set("seen", level)
    end,
}
)luau");
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), fresh_dir("own-states"), {});
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    const auto ses = std::move(opened.session);
    blueprint::Blueprint bp = parse(R"(caliper_blueprint = 4
[[state]]
id = "mode"
type = "integer"
default = 0
[[state]]
id = "steady"
type = "integer"
default = 0
[[state]]
id = "kept"
type = "integer"
default = 75
[[state]]
id = "level"
type = "number"
default = 0.5
min = 0.0
max = 1.0
[[panel]]
id = "main"
primitive = "ui"
)");
    bp.pieces.push_back(piece);
    blueprint::Program prog;
    prog.id = "p_main";
    prog.panel = "main";
    prog.piece = blueprint::PieceRef{piece.name, piece.version, piece.hash, blueprint::PieceFrom::inline_piece};
    bp.programs.push_back(prog);
    ok(*ses, "blueprint.new");
    ok(*ses, "blueprint.set_text", {{"text", blueprint::to_toml(bp)}});

    std::unique_ptr<ImGuiContext, void (*)(ImGuiContext*)> ctx(ImGui::CreateContext(), ImGui::DestroyContext);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(640.0f, 200.0f);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* font_px = nullptr;
    int font_w = 0, font_h = 0;
    io.Fonts->GetTexDataAsRGBA32(&font_px, &font_w, &font_h);
    caliper_host::BlueprintTextures textures;
    BlueprintRuntime rt(textures);

    using Sent = std::vector<std::pair<std::string, nlohmann::json>>;
    struct Waiting {
        std::string panel;
        std::uint64_t command = 0;
        std::future<caliper_builder::CommandResult> result;
    };
    std::vector<Waiting> waiting;
    ImVec2 area = io.DisplaySize;
    // One frame of a window: the queue runs at most `budget` commands, the session publishes, the window reads its
    // answers and draws, and its commands go to the queue. Returns the commands of this draw.
    const auto frame = [&](std::size_t budget = 100) {
        ses->queue().drain(budget);
        const auto shown = ses->publish_frame();
        if (rt.blueprint_generation() == 0) rt.set_blueprint(shown->blueprint->resolved);
        rt.set_frame_snapshot(shown->blueprint, shown->page);
        rt.frame_includes(shown->completed);
        for (auto it = waiting.begin(); it != waiting.end();) {
            if (it->result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                ++it;
                continue;
            }
            const auto result = it->result.get();
            CHECK_MESSAGE(result.ok, result.error.message);
            rt.note_command_answer(it->panel, it->command, &result);
            it = waiting.erase(it);
        }
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("##own_states", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        rt.draw(ImRect(ImVec2(0.0f, 0.0f), area), caliper_host::BlueprintLook{});
        ImGui::End();
        ImGui::Render();
        Sent sent;
        for (auto& command : rt.take_control_commands()) {
            REQUIRE(command.name == "state.set");
            CHECK(command.window_command > 0);
            sent.emplace_back(command.args.at("id"), command.args.at("value"));
            const auto id = command.window_command;
            const auto panel = command.source_panel;
            waiting.push_back({panel, id, ses->queue().submit(std::move(command))});
        }
        return sent;
    };
    const auto value = [&](const char* id) { return ses->frame_snapshot()->page->states.at(id); };
    const auto seen = [&] {
        const auto out = rt.ui_panel_output("main");
        REQUIRE(out);
        REQUIRE_MESSAGE(out->error.ok(), out->error.message);
        REQUIRE(!out->state_writes.empty());
        REQUIRE(out->state_writes.back().id == "seen");
        return out->state_writes.back().value;
    };
    // Another caller of the session.
    const auto other = [&](const char* id, const nlohmann::json& to) {
        caliper_builder::CommandInvocation set;
        set.name = "state.set";
        set.origin = caliper_builder::CommandOrigin::api;
        set.args = {{"id", id}, {"value", to}};
        return ses->queue().submit(std::move(set));
    };

    // The first draw sends its value one time, also while no frame includes the command.
    CHECK(frame() == Sent{{"steady", 1}});
    for (int i = 0; i < 3; ++i) CHECK(frame(0).empty());
    CHECK(value("steady") == 0);
    for (int i = 0; i < 3; ++i) CHECK(frame().empty());
    CHECK(value("steady") == 1);

    // The last valid write of a draw counts, and the next draws read it before the session has it.
    other("mode", 1);
    CHECK(frame() == Sent{{"level", 0.75}});
    CHECK(seen() == 0.5);
    CHECK(frame(0).empty());
    CHECK(value("level") == 0.5);
    CHECK(seen() == 0.75);
    CHECK(frame().empty());
    CHECK(value("level") == 0.75);

    // A window that asks for 1 and then for 0 ends at 0. The answer of the first command does not end the second.
    other("mode", 2);
    CHECK(frame() == Sent{{"level", 1.0}});
    CHECK(frame(0) == Sent{{"level", 0.0}});
    CHECK(frame(1).empty());
    CHECK(value("level") == 1.0);
    CHECK(seen() == 0.0);
    CHECK(frame().empty());
    CHECK(value("level") == 0.0);
    CHECK(seen() == 0.0);

    // The value of another caller shows, and a piece that asks for its own value again sends one command.
    other("steady", 5);
    CHECK(frame() == Sent{{"steady", 1}});
    CHECK(value("steady") == 5);
    CHECK(frame().empty());
    CHECK(value("steady") == 1);

    // A client sets a value after the frame, and the piece then writes back the older value that it read.
    other("kept", 76);
    CHECK(frame(0).empty());
    CHECK(value("kept") == 75);
    for (int i = 0; i < 3; ++i) CHECK(frame().empty());
    CHECK(value("kept") == 76);

    // A refused value is not sent again in each draw. A draw without the write ends the refusal.
    other("steady", 6);
    CHECK(frame() == Sent{{"steady", 1}});
    const auto refused = caliper_builder::CommandResult::failure("", caliper_builder::Error("command.busy", "The session is busy."));
    REQUIRE(waiting.size() == 1);
    rt.note_command_answer("main", waiting[0].command, &refused);
    waiting.clear();
    CHECK(frame(0).empty());
    CHECK(value("steady") == 6);
    CHECK(frame(0).empty());
    // A draw with no room for the piece has no output of it, thus it does not end the refusal.
    area = {4.0f, 4.0f};
    for (int i = 0; i < 2; ++i) CHECK(frame(0).empty());
    area = io.DisplaySize;
    CHECK(frame(0).empty());
    ses->queue().drain();   // The command of the window runs after all in this session, thus set the value back.
    other("steady", 6);
    other("mode", 3);
    CHECK(frame().empty());
    other("mode", 0);
    CHECK(frame() == Sent{{"steady", 1}});
}
