// The surface that draw_instrument() shows: the instrument, or the cover that names what the page waits for.
#include "runtime/blueprint_runtime/instrument_draw.h"

#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/loading/view_loading.h"
#include "runtime/loading/workspace_loading.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/blueprint_runtime/tests/drawn_text.h"
#include "runtime/blueprint_runtime/tests/headless_draw_ui.h"

#include <core/session/frame_snapshot.h>
#include <core/session/shown_panel.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <memory>
#include <string>
#include <utility>

using namespace caliper_host;
using namespace blueprint_test;

TEST_CASE("draw: the page cover names the wait for sources also when a loader is busy") {
    namespace cb = caliper_builder;
    HeadlessDrawUi ui;
    BlueprintRuntime runtime(*ui.textures);
    auto document = std::make_shared<cb::PageBlueprint>();
    document->resolved = parse(R"(caliper_blueprint = 4
[[source]]
id = "m"
catalog = "table:run"
[[panel]]
id = "first"
primitive = "series"
bind = { x = "m.step", y = ["m.loss"] }
[[panel]]
id = "second"
primitive = "series"
bind = { x = "m.step", y = ["m.loss"] }
[layout]
split = "vertical"
children = ["first", "second"]
)");
    runtime.set_blueprint(document->resolved);
    const auto settled = [](const std::string& panel) {
        return cb::ShownPanel::settled(std::make_shared<const PanelData>(
            data({column("x", "m.step", json::array()), column("y", "m.loss", json::array())},
                 blueprint::Primitive::series, panel)), {});
    };
    ProjectLoading load;
    const caliper::LoadStage first_frame{caliper::LoadStageId::frame, "Waiting for the first frame"};
    bool piece_waits = false;
    InstrumentWindow window;
    // A piece without sources reports its own first frame after the panels.
    window.content = [&](const ImRect& area, const ViewLoading&) {
        runtime.draw(area, ui.look);
        if (piece_waits) ViewLoading::observe(first_frame);
    };
    const auto draw = [&](cb::ShownPanel second) {
        auto page = std::make_shared<cb::PageFrame>();
        page->shown = {std::make_shared<const cb::ShownPanel>(settled("first")),
                       std::make_shared<const cb::ShownPanel>(std::move(second))};
        runtime.set_frame_snapshot(document, page);
        InstrumentDraw drawn = InstrumentDraw::instrument;
        ImRect region;
        ui.frame([&](const ImRect& area) {
            region = area;
            drawn = draw_instrument(runtime, load, area, ui.look, {}, {}, false, window);
        });
        CHECK((drawn == InstrumentDraw::loading_cover) == runtime.page_covered());
        return extract_text_in_rect(ImGui::GetDrawData(), region, ui.look);
    };
    for (const bool waits : {false, true}) {
        CAPTURE(waits);
        piece_waits = waits;
        const std::string busy = draw(cb::ShownPanel::loading("second", {{}, true}));
        CHECK(runtime.page_covered());
        CHECK_MESSAGE(busy.find("Receiving sources") != std::string::npos, busy);
        CHECK_MESSAGE(busy.find("Waiting for") == std::string::npos, busy);
        // The states of the sources give their count.
        const std::string pending = draw(cb::ShownPanel::loading(
            "second", {{{"m", "x", caliper::SourceState::ready, 1}, {"n", "y", caliper::SourceState::pending, {}}}, false}));
        CHECK(runtime.page_covered());
        CHECK_MESSAGE(pending.find("Receiving sources, 1 of 2") != std::string::npos, pending);
    }
    draw(settled("second"));
    CHECK_FALSE(runtime.page_covered());
}
