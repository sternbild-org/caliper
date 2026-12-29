// The state of a load, without a page: the progress of its stages, what the views report of a wait, and what a
// loading card says of the run that supplies the sources.
#include "runtime/live/live_attach.h"
#include "runtime/loading/load_progress.h"
#include "runtime/loading/loading_run.h"
#include "runtime/loading/step_rate.h"
#include "runtime/loading/view_loading.h"
#include "runtime/loading/workspace_loading.h"
#include "../../../../tests/support/attached_run.h"
#include "../../../../tests/support/interface_engine/imgui_frame.h"

#include <core/session/run_control.h>
#include <doctest/doctest.h>
#include <imgui_internal.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

using namespace caliper_host;
using caliper_test::AttachedRun;

TEST_CASE("the workspace cover shows elapsed time on the first active report") {
    caliper_ui::test::ImGuiFrame frame;
    LoadProgress load;
    const auto first = load.report({caliper::LoadStageId::sources, "Receiving sources"});
    ImGui::LogToBuffer();
    ProjectLoading::cover(ImGui::GetCurrentWindow()->InnerRect, first);
    const std::string text = ImGui::GetCurrentContext()->LogBuffer.c_str();
    ImGui::LogFinish();
    CHECK(text.find("Receiving sources (0.0s)") != std::string::npos);
}

TEST_CASE("load progress uses the last duration and keeps measured fill during an unknown wait") {
    using caliper::LoadStageId;
    using caliper::LoadUnits;
    using caliper_host::LoadProgress;
    LoadProgress::Durations last{};
    // Example measurements in seconds. Both stages belong to the same instrument.
    last[static_cast<size_t>(LoadStageId::sources)] = 3;
    last[static_cast<size_t>(LoadStageId::upload)] = 1;
    LoadProgress load(last);
    const LoadProgress::Clock::time_point start{};
    const auto before = load.report({LoadStageId::sources, "Receiving sources", LoadUnits{2, 4}}, start);
    CHECK(before.fill == doctest::Approx(0.375));
    const auto more_sources = load.report({LoadStageId::sources, "Receiving sources", LoadUnits{2, 5}}, start);
    CHECK(more_sources.fill == before.fill);
    auto upload = caliper::LoadStage{LoadStageId::upload, "Uploading to the GPU"};
    load.report(upload, start);
    const auto waiting = load.report(upload, start + std::chrono::seconds(2));
    CHECK(waiting.activity);
    CHECK(waiting.elapsed == 2);
    CHECK(waiting.fill == before.fill);
    const auto now = start + std::chrono::seconds(2);
    const auto scan = load.report({LoadStageId::scan, "Scanning", LoadUnits{3, 4}}, now);
    CHECK(scan.fill == 0.75);
    const auto resumed = load.report({LoadStageId::sources, "Receiving sources", LoadUnits{2, 5}}, now);
    CHECK(resumed.fill == scan.fill);
    CHECK(resumed.activity);
    CHECK(resumed.elapsed == 0);
    LoadProgress cold;
    cold.report({LoadStageId::sources, "Receiving sources", LoadUnits{0, 4}}, start);
    const auto compiled = cold.report({LoadStageId::ui_compile, "Compiling interface", LoadUnits{1, 2}}, start);
    CHECK(compiled.fill == 0.5);
}

TEST_CASE("view loading reports a kept frame, a wait, and Source Unavailable as an answer") {
    caliper::SourceGate gate;
    gate.total = 1;
    gate.missing = "values";
    gate.sources["values"] = caliper::SourceState::pending;
    ViewLoading loading(true, true);
    const ViewLoading::Reports start = ViewLoading::reports();
    // A panel that keeps its frame while the source waits.
    ViewLoading::observe(gate, true);
    CHECK(ViewLoading::reports().holds == start.holds + 1);
    CHECK(ViewLoading::reports().waits == start.waits);
    // A panel with no frame to show, by its sources or by its stage.
    ViewLoading::observe(gate);
    ViewLoading::observe({caliper::LoadStageId::sources, "Receiving sources"});
    CHECK(ViewLoading::reports().waits == start.waits + 2);
    // Source Unavailable is an explicit state: an answer, not a wait.
    gate.unavailable = true;
    ViewLoading::observe(gate);
    CHECK(ViewLoading::reports().waits == start.waits + 2);
    CHECK(ViewLoading::reports().holds == start.holds + 1);
}

TEST_CASE("ViewLoading: live UI piece counts report real fractions and singular/plural text") {
    caliper_host::ViewLoading loading(/*collect=*/true, /*project=*/true);
    caliper_host::ViewLoading::note_live_ui_pieces(1, 4);
    CHECK(loading.has_status());
    const auto st3 = loading.stage();
    REQUIRE(st3.has_value());
    CHECK(st3->id == caliper::LoadStageId::ui_compile);
    CHECK(st3->description() == "compiling 3 pieces");
    REQUIRE(st3->fraction().has_value());
    CHECK(*st3->fraction() == doctest::Approx(0.25));

    caliper_host::ViewLoading::note_live_ui_pieces(3, 4);
    const auto st1 = loading.stage();
    REQUIRE(st1.has_value());
    CHECK(st1->description() == "compiling 1 piece");
    REQUIRE(st1->fraction().has_value());
    CHECK(*st1->fraction() == doctest::Approx(0.75));

    caliper_host::ViewLoading::note_live_ui_pieces(4, 4);
    CHECK_FALSE(loading.has_status());
    CHECK_FALSE(loading.stage().has_value());
}

TEST_CASE("run status: a loading card states the step of the run bar") {
    // The data of steps 56 to 64 arrived after the last control report (#445).
    AttachedRun run;
    run.st.state = "running";
    run.st.step = 55;
    caliper_builder::RunReadout readout;
    readout.state = "running";
    readout.step = 64;
    const caliper::LoadStage waiting{caliper::LoadStageId::sources, "Receiving sources", caliper::LoadUnits{0, 4}};
    std::optional<caliper_builder::RunReadout> published;
    const auto detail = [&] {
        LoadingRun frame(&run, {}, {}, readout);
        frame.show_step_of(published);
        CHECK(LoadingRun::readout()->step == LoadingRun::step());
        ProjectLoading load;
        return load.report(waiting, {/*session=*/true}).detail;
    };
    CHECK(detail() == "Receiving sources, 0 of 4, now at step 64");
    // More data came before the frame was published.
    published = readout;
    published->step = 65;
    CHECK(detail() == "Receiving sources, 0 of 4, now at step 65");
    published.reset();
    run.st.state = "stepping";
    run.st.steps_left = 15;
    CHECK(detail() == "Waiting for step 70, now at step 64");
}

TEST_CASE("run status: the rate counts the arrivals of a run that makes steps") {
    using namespace std::chrono_literals;
    StepRate rate;
    // 0 stands for no value, because each rate of a run that steps is larger.
    const auto at = [&](std::chrono::milliseconds time, std::optional<std::int64_t> step, bool stepping = true) {
        return rate.update(stepping, step, StepRate::Clock::time_point(time)).value_or(0.0);
    };
    CHECK(at(0ms, 100) == 0.0);
    CHECK(at(50ms, 102) == doctest::Approx(40.0));
    CHECK(at(1s, 102) == doctest::Approx(40.0));   // a frame without a new step
    // The time of a pause is no part of the rate, and the step at the pause is no arrival after it.
    CHECK(at(2s, 103, false) == 0.0);
    CHECK(at(60s, 103) == 0.0);
    CHECK(at(61s, 104) == 0.0);
    CHECK(at(62s, 106) == doctest::Approx(2.0));
    // Another run starts again, and so does a new attachment.
    CHECK(at(63s, 1) == 0.0);
    CHECK(at(64s, 6) == doctest::Approx(5.0));
    CHECK(at(65s, std::nullopt, false) == 0.0);
    CHECK(at(66s, 7) == 0.0);
    // A run that changes its rate shows the new one after the old arrivals are gone.
    for (int i = 1; i <= 40; ++i) at(66s + i * 100ms, 7 + i);
    CHECK(at(66s + 41 * 100ms, 48) == doctest::Approx(10.0));
}

TEST_CASE("run status: a panel without data waits for no run after the frame says that the run ended") {
    AttachedRun run;
    run.st.state = "running";   // the last state that the script sent
    const caliper_live::Attachment attachment;
    {
        LoadingRun frame(&run, attachment, true, false);
        CHECK(LoadingRun::phase() == caliper::RunPhase::live);
    }
    LoadingRun frame(&run, attachment, true, false, "failed", "No data folder.");
    CHECK(LoadingRun::phase() == caliper::RunPhase::ended);
    // The browser page reads the same end from the readout of the snapshot.
    const std::optional<caliper_builder::RunReadout> published = *LoadingRun::readout();
    LoadingRun page(&run, {}, {}, published);
    CHECK(LoadingRun::phase() == caliper::RunPhase::ended);
    CHECK(LoadingRun::failure().empty());
}
