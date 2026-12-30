// A partial import keeps the loader outputs and reports the first refusal.
#include "app/builder/builder_import.h"

#include "protocol/caliper_codes.gen.h"

#include <doctest/doctest.h>

TEST_CASE("A file reply can have sources and refusals" * doctest::test_suite("components")) {
    using caliper_builder::CommandResult;
    caliper_host::BuilderImport files;
    std::promise<CommandResult> reply;
    files.start(reply.get_future());
    CHECK(files.pending());
    CHECK_FALSE(files.finish());
    reply.set_value(CommandResult::success("import", {
        {"loaders", {{{"id", "table"}, {"outputs", {"z", 1, "a"}}}}},
        {"refused", {{{"path", "bad.csv"}, {"message", "Missing column"}}}}
    }));
    const auto result = files.finish();
    REQUIRE(result);
    CHECK(result->ok);
    CHECK_FALSE(files.pending());
    CHECK(files.fresh() == std::vector<std::string>{"z", "a"});
    CHECK(files.loader("a") == "table");
    CHECK(files.catalog("table") == std::vector<std::string>{"a", "z"});
    REQUIRE(files.refused().size() == 1);
    CHECK(files.refused().front().path == "bad.csv");
    CHECK(result->error.code == caliper_codes::kLoaderRefused);
    CHECK(result->error.message == "Missing column");
    CHECK_FALSE(files.finish());
}
