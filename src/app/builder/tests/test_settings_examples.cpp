#include "app/builder/agent_settings.h"
#include "app/shell/desktop_settings.h"
#include "core/commands/permissions.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>

namespace {
namespace fs = std::filesystem;
const auto examples = fs::path(CALIPER_TEST_SOURCE_ROOT) / "examples/documentation";
}

TEST_SUITE("settings") {
TEST_CASE("the desktop reads the example interface size") {
    caliper_host::DesktopSettings settings;
    settings.start(examples);
    CHECK(settings.zoom_editable());
    CHECK(settings.zoom().percent() == 110);  // Size requested in Inline Chat Setup.
}

TEST_CASE("the widget settings retain the example provider choices") {
    const auto path = examples / "providers.json";
    caliper_host::AgentSettingsData settings;
    REQUIRE(caliper_host::read_agent_settings(path.string(), &settings));
    const auto expected = nlohmann::json::parse(std::ifstream(path));
    CHECK(settings.preset == expected.at("preset"));
    for (const auto& [name, choice] : expected.at("providers").items()) {
        const auto& saved = settings.providers.at(name);
        CHECK(saved.model == choice.at("model"));
        CHECK(saved.effort == choice.value("effort", ""));
        CHECK(saved.base_url == choice.value("base_url", ""));
    }
}

TEST_CASE("the example modes and rules pass the session file reader") {
    size_t count = 0;
    for (const auto& entry : fs::recursive_directory_iterator(examples)) {
        if (entry.path().filename() != "permissions.json") continue;
        ++count;
        CAPTURE(entry.path());
        const auto read = caliper_builder::read_agent_permissions(entry.path().string());
        REQUIRE(read.readable);
        REQUIRE(read.problems.empty());
        const auto expected = nlohmann::json::parse(std::ifstream(entry.path()));
        const auto& modes = expected.at("modes");
        CHECK(caliper_builder::agent_mode_name(read.file.chat) == modes.at("chat"));
        CHECK(read.file.rules.size() == expected.value("rules", nlohmann::json::array()).size());
    }
    CHECK(count > 0);
}
}
