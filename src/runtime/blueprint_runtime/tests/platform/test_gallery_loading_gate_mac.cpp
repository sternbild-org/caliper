// Checks complete panel frames through source arrival, live updates, cursor moves and run changes.
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "core/stores/export_service.h"
#include "runtime/ui/sternbild_theme.h"
#include <compute/programs/pieces.h>
#include <core/session/frame_snapshot.h>
#include <core/session/history.h>
#include <core/session/values.h>
#include <doctest/doctest.h>
#include <imgui.h>
#include <stb_image.h>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "compute/gfx/metal_backend.h"
#include "gpu/shaders/generated/programs_metal.h"

namespace {
using namespace caliper_host;
using namespace blueprint_test;
namespace bp = caliper_builder::blueprint;
namespace fs = std::filesystem;

caliper_builder::SlotData color_source(const char* slot, std::int64_t step, bool next) {
    const std::vector<std::uint8_t> rgba = next
        ? std::vector<std::uint8_t>{220, 100, 40, 255, 220, 100, 40, 255, 220, 100, 40, 255, 220, 100, 40, 255}
        : std::vector<std::uint8_t>{40, 150, 190, 255, 40, 150, 190, 255, 40, 150, 190, 255, 40, 150, 190, 255};
    auto out = tensor(slot, slot, caliper_builder::DType::u8, {2, 2, 4}, rgba);
    out.step = step;
    return out;
}

void check_reference(const fs::path& path, const Image& actual, bool update) {
    // The gallery format specifies 960 by 600 pixels in tests/support/gallery/manifest.json.
    if (update) {
        std::string why;
        REQUIRE_MESSAGE(export_write_png_atomic(path.string(), actual.px.data(), 960, 600, &why), why);
    }
    int w = 0, h = 0, channels = 0;
    auto* pixels = stbi_load(path.string().c_str(), &w, &h, &channels, 4);
    REQUIRE(pixels != nullptr);
    REQUIRE(w == 960);
    REQUIRE(h == 600);
    std::size_t different = 0;
    for (std::size_t i = 0; i < actual.px.size(); i += 4) {
        bool mismatch = false;
        for (std::size_t c = 0; c < 3; ++c)
            mismatch |= actual.px[i + c] != pixels[i + c];
        different += mismatch;
    }
    stbi_image_free(pixels);
    // The stored gallery contract sets tolerance_ratio to 0.005 in manifest.json.
    CHECK(double(different) / (960 * 600) <= 0.005);
}
}  // namespace

TEST_CASE("gallery loading gate: complete frames through source arrival and live swap" * doctest::test_suite("gpu_long")) {
    auto* c = canvas();
    if (!c) return;
    REQUIRE(c->resize(960, 600));
    const fs::path dir = fs::path(CALIPER_GALLERY_DIR) / "loading_gate";
    std::ifstream file(dir / "loading_gate.blueprint.toml");
    std::ostringstream text;
    text << file.rdbuf();
    auto blueprint = parse(text.str());
    const auto hash = caliper_builder::programs::piece_hash(blueprint.pieces.front());
    const bool update = std::getenv("CALIPER_TEST_UPDATE_GALLERY") != nullptr;
    if (update) {
        blueprint.programs.front().piece->hash = hash;
        std::ofstream updated(dir / "loading_gate.blueprint.toml");
        updated << bp::to_toml(blueprint);
    }
    REQUIRE(blueprint.programs.front().piece->hash == hash);
    namespace cb = caliper_builder;
    auto document = std::make_shared<cb::PageBlueprint>();
    document->resolved = blueprint;
    cb::PanelTrack track;
    cb::PanelData data_now;
    cb::CursorState cursor;
    std::string run;
    data_now = data({color_source("left", 1, false)}, bp::Primitive::ui, "main");
    data_now.sources = {{"left", "left", caliper::SourceState::ready, 1},
                            {"right", "right", caliper::SourceState::pending, {}}};
    std::unique_ptr<BlueprintRuntime> runtime;
    c->with_context([&] {
        runtime = std::make_unique<BlueprintRuntime>(c->textures());
        runtime->set_blueprint(blueprint);
        ImGui::GetIO().AddFocusEvent(true);
        ImGui::GetIO().AddMousePosEvent(-100, -100);
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        ImGui::GetIO().AddMouseButtonEvent(1, false);
        ImGui::GetIO().AddMouseButtonEvent(2, false);
        runtime->set_scene_layer([c](std::unique_ptr<caliper_gfx::Backend>* owned,
            caliper_gfx::Backend** gfx, const caliper_gfx::ProgramDesc** programs, std::string*) {
            *owned = caliper_gfx::make_metal_backend(c->native_device(), c->native_queue());
            *gfx = owned->get();
            *programs = caliper_gfx::shaders::kMetalPrograms;
            return *gfx != nullptr;
        });
    });
    auto frame = [&](bool allow_mixed = false) {
        auto page = std::make_shared<cb::PageFrame>();
        page->run = run;
        page->cursor = cursor;
        page->panels.push_back(std::make_shared<const cb::PanelData>(data_now));
        cb::advance_panel(track, page->panels.front(), {});
        page->shown.push_back(track.shown);
        runtime->set_frame_snapshot(document, page);
        Image image{960, 600, {}};
        std::string why;
        REQUIRE_MESSAGE(c->render_step(1.0f / 60, nullptr,
            [&](const ImRect& area) { runtime->draw(area, c->look()); }, &image.px, &why), why);
        const auto output = runtime->ui_panel_output("main");
        REQUIRE(output.has_value());
        REQUIRE_MESSAGE(output->error.ok(), output->error.message);
        CHECK_FALSE(output->partial_frame);
        const auto old_pixels = image.count(near(0xffbe9628u)).n;
        const auto new_pixels = image.count(near(0xff2864dcu)).n;
        // The saved complete frames contain 392,048 pixels of one source color and none of the other.
        if (!allow_mixed) CHECK((old_pixels == 0 || new_pixels == 0));
        return image;
    };
    auto complete_frame = [&](bool allow_mixed = false) {
        Image image;
        do {
            image = frame(allow_mixed);
        } while (runtime->ui_panel_output("main")->loading);
        return image;
    };
    auto loading = frame();
    CHECK(track.shown->phase() == cb::ShownPanel::Phase::loading);
    // The page cover stays while a visible panel is Loading.
    CHECK(runtime->page_covered());
    CHECK(runtime->ui_panel_output("main")->source_gate.ready == 1);
    CHECK(loading.count(near(0xffbe9628u)).n == 0);
    check_reference(dir / "loading.png", loading, update);
    data_now.slots.push_back(color_source("right", 1, false));
    data_now.sources[1] = {"right", "right", caliper::SourceState::ready, 1};
    ++data_now.generation;
    const Image before = complete_frame();
    CHECK(track.shown->phase() == cb::ShownPanel::Phase::settled);
    CHECK_FALSE(runtime->page_covered());
    const auto first_step = data_now;
    // Each complete reference contains the fixture's source color; the PNG comparison checks its full extent.
    CHECK(before.count(near(0xffbe9628u)).n > 0);
    data_now.slots = {color_source("left", 2, true)};
    data_now.sources = {{"left", "left", caliper::SourceState::ready, 2},
                            {"right", "right", caliper::SourceState::pending, {}}};
    ++data_now.generation;
    const auto held = frame();
    CHECK(track.shown->phase() == cb::ShownPanel::Phase::held);
    CHECK(runtime->ui_panel_output("main")->kept_last_good_frame);
    // A newer live step that is still arriving is the normal flow: the held frame stays unmarked.
    CHECK_FALSE(runtime->ui_panel_output("main")->held_mark);
    CHECK(held.px == before.px);
    check_reference(dir / "live_held.png", held, update);
    // Own cadence: left@2 and right@1 complete without waiting for right@2.
    data_now.slots = {color_source("left", 2, true), color_source("right", 1, false)};
    data_now.sources = {{"left", "left", caliper::SourceState::ready, 2},
                            {"right", "right", caliper::SourceState::ready, 1}};
    ++data_now.generation;
    const Image own_cadence = complete_frame(true);
    CHECK(own_cadence.count(near(0xff2864dcu)).n > 0);
    CHECK(own_cadence.count(near(0xffbe9628u)).n > 0);
    CHECK(runtime->ui_panel_output("main")->shown_step == 2);
    data_now.slots[1] = color_source("right", 2, true);
    data_now.sources[1].step = 2;
    ++data_now.generation;
    // While right@2 uploads, the held previous frame is the mixed own_cadence frame.
    const Image swapped = complete_frame(true);
    CHECK(swapped.count(near(0xff2864dcu)).n > 0);
    CHECK(swapped.count(near(0xffbe9628u)).n == 0);
    CHECK(runtime->ui_panel_output("main")->shown_step == 2);
    check_reference(dir / "live_swap.png", swapped, update);
    const auto latest_step = data_now;
    // A placed cursor asks for step 1 while the panel keeps its complete step 2 frame.
    cursor.live = false;
    cursor.step = cursor.first = 1;
    cursor.latest = 2;
    data_now = first_step;
    data_now.sources[1].state = caliper::SourceState::pending;
    data_now.sources[1].step.reset();
    ++data_now.generation;
    const auto backward_held = frame();
    CHECK(runtime->ui_panel_output("main")->kept_last_good_frame);
    // The kept step 2 frame carries its held mark from the first held frame; the graph stays whole.
    CHECK(runtime->ui_panel_output("main")->held_mark);
    CHECK(runtime->ui_panel_output("main")->shown_step == 2);
    CHECK(backward_held.count(near(sternbild::col::status_wait)).n > 0);
    CHECK(swapped.count(near(sternbild::col::status_wait)).n == 0);
    CHECK(backward_held.count(near(0xff2864dcu)).n == swapped.count(near(0xff2864dcu)).n);
    // The cursor follows the run again and the step 2 data completes.
    cursor = {};
    data_now = latest_step;
    ++data_now.generation;
    const Image current_again = complete_frame();
    // The plate goes in the frame in which the panel shows the requested step again.
    CHECK_FALSE(runtime->ui_panel_output("main")->held_mark);
    CHECK(current_again.count(near(sternbild::col::status_wait)).n == 0);
    std::vector<caliper_builder::PanelData> retained{first_step, data_now};
    // The installed Stable Diffusion demo uses 51 PNDM evaluations.
    for (std::int64_t step = 3; step <= 51; ++step) {
        data_now.slots = {color_source("left", step, step % 2 == 0), color_source("right", step, step % 2 == 0)};
        for (auto& binding : data_now.sources) binding.step = step;
        ++data_now.generation;
        complete_frame();
        retained.push_back(data_now);
    }
    auto scrub = [&](std::int64_t step) {
        CAPTURE(step);
        data_now = retained.at(static_cast<std::size_t>(step - 1));
        ++data_now.generation;
        const auto image = frame();
        const auto output = runtime->ui_panel_output("main");
        CHECK_FALSE(output->loading);
        CHECK_FALSE(output->kept_last_good_frame);
        CHECK(output->shown_step == step);
        CHECK(image.count(near(step % 2 == 0 ? 0xff2864dcu : 0xffbe9628u)).n > 0);
    };
    for (std::int64_t step = 51; step >= 1; --step) scrub(step);
    for (std::int64_t step = 1; step <= 51; ++step) scrub(step);
    // Another run replaces the input: the panel drops the old run's frame and starts from the loading surface.
    run = "run-a";
    track = {};
    const Image run_a = complete_frame();
    CHECK(run_a.count(near(0xffbe9628u)).n > 0);
    run = "run-b";
    track = {};
    data_now.sources[1].state = caliper::SourceState::pending;
    data_now.sources[1].step.reset();
    ++data_now.generation;
    const Image switched = frame();
    CHECK(track.shown->phase() == cb::ShownPanel::Phase::loading);
    // Another run starts again from the page cover.
    CHECK(runtime->page_covered());
    CHECK(runtime->ui_panel_output("main")->loading);
    CHECK_FALSE(runtime->ui_panel_output("main")->kept_last_good_frame);
    CHECK_FALSE(runtime->ui_panel_output("main")->held_mark);
    CHECK(switched.count(near(0xffbe9628u)).n == 0);
    CHECK(switched.count(near(0xff2864dcu)).n == 0);
    run.clear();
    track = {};
    data_now.slots.pop_back();
    data_now.sources[1].state = caliper::SourceState::unavailable;
    ++data_now.generation;
    const auto empty = frame();
    CHECK(runtime->ui_panel_output("main")->empty_state);
    CHECK(empty.count(near(0xff2864dcu)).n == 0);
    check_reference(dir / "empty.png", empty, update);
    c->with_context([&] { runtime.reset(); });
}
