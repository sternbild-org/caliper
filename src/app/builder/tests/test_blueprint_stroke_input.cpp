// Stroke Evidence receives pad input across changes of mode and cursor.
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/builder/builder_pane.h"
#include "app/pages/instrument_page.h"
#include "blueprint_test_data.h"
#include "blueprint_test_workspace.h"
#include "core/loaders/tensor.h"
#include "core/session/frame_snapshot.h"
#include "core/session/history.h"
#include "core/session/page_snapshot.h"
#include "core/session/session.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/stroke_evidence.h"
#include "support/builder/page_session.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <set>
#include <string>
#include <vector>

using namespace caliper_host;
using blueprint_test::HeadlessPageUi;
using blueprint_test::PageSession;

// The reply of one evaluation, in the form that the wrapper of the model sends.
static caliper_builder::TensorData evaluation_reply(char name, int step) {
    const auto views = nlohmann::json::array({
        {"input", {28, 28}}, {"classification", {1, 795}}, {"probs", {1, 10}}, {"conv1.act", {32, 26, 26}},
        {"conv2.act", {64, 24, 24}}, {"dropout1.act", {64, 12, 12}}, {"fc1.act", {1, 128}},
        {"dropout2.act", {1, 128}}, {"fc2.act", {1, 10}}, {"occlusion", {530, 12}}});
    const std::string header = nlohmann::json{{"format", "instrument_eval/1"}, {"single", true},
        {"id", std::string(32, name)}, {"step", step}, {"views", views}}.dump();
    std::vector<float> data{static_cast<float>(header.size())};
    data.insert(data.end(), header.begin(), header.end());
    std::vector<float> values(784 + 795 + 10 + 32 * 26 * 26 + 64 * 24 * 24 + 64 * 12 * 12 + 256 + 10);
    values[784] = static_cast<float>(step);
    std::fill_n(values.begin() + 784 + 785, 20, 0.1f);
    data.insert(data.end(), values.begin(), values.end());
    for (int row = 0; row < 530; ++row) {
        data.push_back(1);
        data.push_back(static_cast<float>(step));
        data.insert(data.end(), 10, -2.302585f);
    }
    return blueprint_test::f32("", "", {1, static_cast<std::int64_t>(data.size())}, data).tensor;
}

TEST_CASE("blueprint page: Build keeps the pad and the result of Stroke Evidence") {
    const std::filesystem::path ws = blueprint_test::fresh_dir("page-stroke-build");
    const std::filesystem::path demo = CALIPER_EXAMPLES_DIR "/mnist";
    for (const char* part : {"pieces", "instruments/stroke_evidence"}) {
        std::filesystem::create_directories((ws / part).parent_path());
        std::filesystem::copy(demo / part, ws / part, std::filesystem::copy_options::recursive);
    }
    HeadlessPageUi ui;
    set_program_workspace([ws] { return ws.string(); });
    PageSession fixture(ws);
    fixture.open("stroke_evidence");
    auto& session = *fixture.app.session();
    auto& page = fixture.page;
    const auto draw = [&] {
        fixture.app.frame();
        ui.frame(fixture.app, [&] { page.draw(fixture.app, "headless", nullptr); });
        const auto* pen = page.stroke_runtime()->stroke_controller();
        REQUIRE(pen);
        return pen;
    };
    const auto* pen = draw();
    const std::string pad = pen->bindings.pad, catalog = pen->bindings.full.catalog, result(32, 'a');
    session.history().append_view(catalog, 5, evaluation_reply('a', 5));
    while (pen->displayed_id().empty()) pen = draw();

    // The square of the pad is at the top of its panel.
    const std::string stroke = "drag panel:" + pad + " .4 .2 to panel:" + pad + " .6 .25";
    const auto play = [&](const std::string& step) {
        BlueprintUiDriver driver(step, "");
        while (!driver.done() || !driver.released()) {
            driver.feed(page);
            driver.begin_draw("blueprint", fixture.app);
            draw();
            driver.finish_draw(page, fixture.app, {});
        }
        REQUIRE_MESSAGE(driver.error().empty(), driver.error());
        return draw();
    };
    pen = play(stroke);
    const auto revision = pen->revision();
    const auto ink = pen->pixels();
    REQUIRE(*std::max_element(ink.begin(), ink.end()) > 0);
    for (const bool build : {true, false, true}) {
        CAPTURE(build);
        page.builder()->set_build_mode(build);
        draw();
        pen = draw();
        CHECK(pen->revision() == revision);
        CHECK(pen->pixels() == ink);
        CHECK(pen->displayed_id() == result);
    }

    SUBCASE("A person draws in Build") {
        CHECK(play("click ui:" + pad + ":Clear")->pixels() == std::vector<float>(784));
        const auto drawn = play(stroke)->pixels();
        CHECK(*std::max_element(drawn.begin(), drawn.end()) > 0);
        page.builder()->set_build_mode(false);
        draw();
        CHECK(draw()->pixels() == drawn);
    }
    SUBCASE("A draft has its own ink and result") {
        // Build draws the draft, whose evaluations have other names. The page still shows the instrument.
        const std::string text = blueprint_test::read_text((demo / "instruments/stroke_evidence/stroke_evidence.blueprint.toml").string());
        blueprint_test::ok(session, "blueprint.new", {{"title", "Draft"}, {"staged", true}});
        blueprint_test::ok(session, "blueprint.set_text", {{"text", text}, {"staged", true}});
        do pen = draw();
        while (!page.stroke_runtime()->stroke_frame(pad));
        CHECK(pen->bindings.full.catalog != catalog);
        CHECK(pen->pixels() == std::vector<float>(784));
        CHECK(pen->displayed_id().empty());
        page.builder()->set_build_mode(false);
        pen = draw();
        CHECK(pen->bindings.full.catalog == catalog);
        while (pen->displayed_id().empty()) pen = draw();
        CHECK(pen->displayed_id() == result);
    }
    set_program_workspace({});
}

TEST_CASE("blueprint page: an edit of the pad with a held cursor counts and moves the page to the present step") {
    const std::filesystem::path ws = blueprint_test::fresh_dir("page-stroke-held");
    const std::filesystem::path demo = CALIPER_EXAMPLES_DIR "/mnist";
    for (const char* part : {"pieces", "instruments/stroke_evidence"}) {
        std::filesystem::create_directories((ws / part).parent_path());
        std::filesystem::copy(demo / part, ws / part, std::filesystem::copy_options::recursive);
    }
    HeadlessPageUi ui;
    set_program_workspace([ws] { return ws.string(); });
    PageSession fixture(ws);
    fixture.open("stroke_evidence");
    auto& session = *fixture.app.session();
    auto& page = fixture.page;
    const auto draw = [&] {
        fixture.app.frame();
        ui.frame(fixture.app, [&] { page.draw(fixture.app, "headless", nullptr); });
        const auto* pen = page.stroke_runtime()->stroke_controller();
        REQUIRE(pen);
        return pen;
    };
    const auto live = [&] { return session.frame_snapshot()->page->cursor.live; };
    const auto* pen = draw();
    const std::string pad = pen->bindings.pad;
    session.history().append_view(pen->bindings.full.catalog, 5, evaluation_reply('a', 5));
    while (pen->displayed_id().empty()) pen = draw();
    // The picture of the pad shows the cursor before the person acts on it.
    const auto hold = [&] {
        blueprint_test::ok(session, "cursor.set", {{"step", 5}});
        const auto shown = [&] { return page.stroke_runtime()->stroke_frame(pad); };
        do draw();
        while (live() || !shown() || shown()->cursor.live);
    };
    // Runs one step of the script. Returns the drawing after the page is live and the edit had its draws.
    const auto act = [&](const std::string& step) {
        const auto before = draw()->revision();
        BlueprintUiDriver driver(step, "");
        while (!driver.done() || !driver.released()) {
            driver.feed(page);
            driver.begin_draw("blueprint", fixture.app);
            draw();
            driver.finish_draw(page, fixture.app, {});
        }
        REQUIRE_MESSAGE(driver.error().empty(), driver.error());
        while (!live()) draw();
        CHECK(draw()->revision() > before);
        return draw()->pixels();
    };
    const auto columns = [](const std::vector<float>& ink) {
        std::set<std::size_t> out;
        for (std::size_t i = 0; i < ink.size(); ++i)
            if (ink[i] > 0) out.insert(i % 28);
        return out;
    };
    // The square of the pad is at the top of its panel.
    const std::string stroke = "drag panel:" + pad + " .4 .2 to panel:" + pad + " .6 .25", clear = "click ui:" + pad + ":Clear";
    const auto whole = columns(act(stroke));
    REQUIRE(whole.size() > 1);
    CHECK(columns(act(clear)).empty());

    hold();
    CHECK(columns(act(stroke)) == whole);
    hold();
    CHECK(columns(act(clear)).empty());
    hold();
    CHECK_FALSE(columns(act("click ui:" + pad + ":7")).empty());
    set_program_workspace({});
}
