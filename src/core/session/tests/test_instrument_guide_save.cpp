#include "core/session/tests/helpers.h"
#include "support/blueprint_instrument_fixture.h"

#include <doctest/doctest.h>
#include <string>
#include <toml++/toml.hpp>

using namespace session_test;

TEST_CASE("instrument.save keeps the guide of the target manifest only") {
    const auto workspace = fresh_dir("instrument-guide-save");
    const auto folder = fs::path(workspace) / "instruments" / "channels";
    caliper_test::write_blueprint_instrument(folder, "channels", "local.channels", "1.0.0",
        caliper_test::kValidBlueprint, R"(
[guide]
question = "Which channel changed?"
instruction = "Select a channel."
)");

    {
        auto session = open_session(workspace);
        ok(*session, "blueprint.new", {{"title", "Signal Detail"}});
        ok(*session, "instrument.save", {{"id", "channels"}, {"overwrite", true}});
    }
    auto reopened = open_session(workspace);
    ok(*reopened, "instrument.open", {{"id", "channels"}});
    const auto saved = toml::parse_file((folder / "channels.caliper.toml").string());
    CHECK(saved["instrument"]["name"].value_or(std::string{}) == "Signal Detail");
    CHECK(saved["guide"]["question"].value_or(std::string{}) == "Which channel changed?");
    CHECK(saved["guide"]["instruction"].value_or(std::string{}) == "Select a channel.");

    const auto other = ok(*reopened, "instrument.save", {{"id", "other"}});
    const auto path = fs::path(workspace) / other.at("manifest").get<std::string>();
    CHECK_FALSE(toml::parse_file(path.string()).contains("guide"));
}

TEST_CASE("Save as Copy saves without a guide when the original has no manifest") {
    const auto workspace = fresh_dir("instrument-guide-lost-original");
    const auto folder = fs::path(workspace) / "instruments" / "channels";
    caliper_test::write_blueprint_instrument(folder, "channels", "local.channels", "1.0.0",
        caliper_test::kValidBlueprint, R"(
[guide]
question = "Which channel changed?"
instruction = "Select a channel."
)");

    auto session = open_session(workspace);
    ok(*session, "instrument.open", {{"id", "channels"}});
    REQUIRE(fs::remove(folder / "channels.caliper.toml"));
    caliper_builder::CommandInvocation copy;
    copy.name = "instrument.save";
    copy.args = {{"id", "channels_copy"}};
    copy.instrument_save_copy = true;
    const auto result = session->follow_job(session->invoke(copy));
    REQUIRE_MESSAGE(result.ok, result.error.code << ": " << result.error.message);
    const auto saved = caliper_builder::command_result_value(result);
    const auto path = fs::path(workspace) / saved.at("manifest").get<std::string>();
    CHECK_FALSE(toml::parse_file(path.string()).contains("guide"));
}
