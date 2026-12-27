// A blueprint shot owns the whole canvas when the caller omits the window bars.
// The test keeps the session and its open tray on the ImGui thread without a renderer.
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/pages/instrument_page.h"
#include "blueprint_test_workspace.h"
#include "support/headless_landing_ui.h"

#include <doctest/doctest.h>

#include <fstream>

TEST_CASE("A chromeless blueprint shot gives the instrument the whole canvas even with an open Jobs tray") {
    using namespace caliper_host;
    HeadlessLandingUi ui;
    const std::filesystem::path ws = blueprint_test::fresh_dir("chromeless-blueprint");
    const auto file = ws / "board.blueprint.toml";
    std::ofstream(file) << "caliper_blueprint = 4\n[instrument]\ntitle = 'Board'\n"
                           "[[panel]]\nid = 'note'\nprimitive = 'text'\noptions = { text = 'Note' }\n";

    AppSession app;
    AppSession::Options options;
    options.workspace = ws.string();
    AppSession::Hooks hooks;
    hooks.run_job = [](const std::string&, std::function<void()> work) {
        work();
        return std::string();
    };
    app.start(options, hooks);
    app.ensure_open();
    app.frame();
    REQUIRE_MESSAGE(app.session(), app.open_error());
    BlueprintPage page(/*live_pieces=*/false);
    std::string error;
    REQUIRE_MESSAGE(page.enter_file(app, file.string(), &error), error);
    JobsTray tray;
    JobSystem::JobView job;
    job.label = "instrument.build";
    job.running = true;
    tray.begin_frame({job}, 0);
    tray.begin_frame({job}, JobsTrayPresence::kOpenDelay);
    REQUIRE(tray.open());

    const auto draw = [&](bool chromeless) {
        app.session()->publish_frame();
        ui.frame([&] {
            const auto canvas = work_area();
            page.draw(app, "headless", &tray, false, nullptr, false, nullptr, chromeless);
            const auto area = work_area();
            float bounds[4];
            CHECK(page.item_rect("page:home", bounds) == !chromeless);
            REQUIRE(page.item_rect("panel:note", bounds));
            if (chromeless) {
                CHECK(area.Min.y == canvas.Min.y);
                CHECK(area.Max.y == canvas.Max.y);
            } else {
                CHECK(area.Min.y > canvas.Min.y);
                CHECK(area.Max.y < canvas.Max.y - kJobsTrayHeight);
            }
        });
    };
    draw(false);
    draw(true);
    app.close();
}
