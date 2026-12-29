// Check the published cases with the command layer's own parser and validator.
#include <core/commands/schema.h>

#include <doctest/doctest.h>

#include <fstream>
#include <map>
#include <string>

namespace {

using nlohmann::json;

json fixture(const char* name) {
    std::ifstream input(std::string(CALIPER_TEST_SOURCE_ROOT) + "/tests/commands/schema_suite/fixtures/" + name);
    REQUIRE_MESSAGE(input, name);
    return json::parse(input);
}

TEST_CASE("command schemas agree with the draft 2020-12 cases in the subset") {
    // Only the listed outcome at this exact upstream pointer is expected.
    // Consume each discrepancy once. A fix or a removed case leaves a stale entry.
    std::map<std::string, std::string> known;
    const auto issues = fixture("known_failures.json");
    REQUIRE(issues.is_array());
    for (const auto& issue : issues) {
        REQUIRE_FALSE(issue.at("issue").get<std::string>().empty());
        for (const auto& id : issue.at("cases")) {
            const auto added = known.emplace(id.get<std::string>(), issue.at("outcome").get<std::string>());
            REQUIRE(added.second);
        }
    }

    const auto groups = fixture("inside.json");
    REQUIRE_FALSE(groups.empty());
    for (const auto& row : groups.items()) {
        const auto& group = row.value();
        CAPTURE(row.key());
        const auto& schema = group.at("schema");
        const auto& tests = group.at("tests");
        REQUIRE_FALSE(tests.empty());
        const auto error = caliper_builder::check_command_schema(schema);
        for (std::size_t i = 0; i < tests.size(); ++i) {
            const std::string id = row.key() + "/tests/" + std::to_string(i);
            const auto& test = tests.at(i);
            INFO(id << " " << test.at("description").get<std::string>());
            std::string outcome;
            if (error) {
                CHECK(error.code == "command.bad_schema");
                outcome = "schema refused";
            } else {
                const auto verdict = caliper_builder::validate_command_value(schema, test.at("data"));
                if (verdict) CHECK(verdict.code == "command.invalid_args");
                if (verdict.ok() == test.at("valid").get<bool>()) continue;
                outcome = verdict.ok() ? "invalid value accepted" : "valid value refused";
            }
            const auto it = known.find(id);
            CHECK_MESSAGE(it != known.end(), outcome);
            if (it != known.end()) {
                CHECK(it->second == outcome);
                known.erase(it);
            }
        }
    }
    for (const auto& [id, outcome] : known)
        FAIL_CHECK("Remove stale failure for " << id << " (" << outcome << ")");
}

TEST_CASE("the command validator refuses each draft 2020-12 schema outside the subset") {
    const auto groups = fixture("outside.json");
    REQUIRE_FALSE(groups.empty());
    for (const auto& row : groups.items()) {
        const auto& group = row.value();
        INFO(row.key() << " " << group.at("reason").get<std::string>());
        const auto error = caliper_builder::check_command_schema(group.at("schema"));
        CHECK(error.code == "command.bad_schema");
    }
}

}  // namespace
