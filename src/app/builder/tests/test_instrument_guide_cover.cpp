// The desktop cover must use the selected manifest from the current scan.
#include "app/builder/blueprint_page.h"
#include "app/shell/demo_workspace.h"
#include "blueprint_test_workspace.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "runtime/live/live_attach.h"
#include "runtime/loading/loading_run.h"
#include "support/blueprint_instrument_fixture.h"
#include "support/headless_landing_ui.h"

#include <doctest/doctest.h>
#include <algorithm>
#include <filesystem>
#include <string>

TEST_CASE("The opening cover follows the selected instrument across a workspace rescan") {
    using namespace caliper_host;
    const std::filesystem::path root = blueprint_test::fresh_dir("guide-cover");
    const auto write = [&](const std::string& question) {
        caliper_test::write_blueprint_instrument(root / "instruments/channels", "channels", "local.channels",
            "1.0.0", caliper_test::kValidBlueprint,
            "[guide]\nquestion = \"" + question + "\"\ninstruction = \"Select a channel.\"\n");
    };
    write("Which channel changed?");
    InstrumentLoader loader(host_caps(), (root / "data").string());
    loader.set_workspace(root.string());
    REQUIRE(loader.rescan_workspace() == 1);
    HeadlessLandingUi ui;
    BlueprintPage page(false);
    caliper_live::Attachment attachment;
    const auto cover = [&](const char* id) {
        std::string text;
        ui.frame([&] {
            LoadingRun frame(nullptr, attachment, false, false, {}, {}, nullptr, &loader);
            ImGui::LogToBuffer();
            page.draw_opening(false, true, id);
            text = ui.ctx->LogBuffer.c_str();
            ImGui::LogFinish();
        });
        return text;
    };
    const auto first = cover("channels");
    CHECK(first.find("Example blueprint") != std::string::npos);
    CHECK(first.find("Which channel changed?") != std::string::npos);
    CHECK(first.find("Select a channel.") != std::string::npos);
    CHECK(cover("other").find("Which channel changed?") == std::string::npos);

    write("Which channel is active?");
    REQUIRE(loader.rescan_workspace() == 1);
    const auto next = cover("channels");
    CHECK(next.find("Which channel is active?") != std::string::npos);
    CHECK(next.find("Which channel changed?") == std::string::npos);
}

TEST_CASE("The start screen pairs each MNIST question with its instrument name") {
    using namespace caliper_host;
    const auto demos = discover_builtin_demos(CALIPER_EXAMPLES_DIR);
    const auto demo = std::find_if(demos.begin(), demos.end(), [](const BuiltInDemo& d) { return d.id == "mnist"; });
    REQUIRE(demo != demos.end());
    REQUIRE_FALSE(demo->part_names.empty());
    REQUIRE(demo->part_names.size() == demo->part_ids.size());
    REQUIRE(demo->part_names.size() == demo->part_questions.size());
    for (size_t i = 0; i < demo->part_names.size(); ++i) {
        const auto& id = demo->part_ids[i];
        const auto file = std::filesystem::path(demo->source_dir) / "instruments" / id / (id + ".caliper.toml");
        const auto result = parse_manifest_file(file.string());
        REQUIRE(result.ok);
        REQUIRE(result.manifest.guide);
        CHECK(demo->part_names[i] == result.manifest.guide->title);
        CHECK(demo->part_questions[i] == result.manifest.guide->question);
    }
}
