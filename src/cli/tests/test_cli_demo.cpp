// The command uses the selected catalog and runtime for the removal result.
#include "cli/cli_demo.h"

#include "cli/cli.h"
#include "cli/tests/demo_support.h"
#include "protocol/net/json.h"

#include <doctest/doctest.h>

#include <filesystem>
#include <sstream>
#include <string>

TEST_CASE("demo remove reports the directory it removed from the selected runtime") {
    TempDir temp("command");
    CliContext ctx;
    ctx.setup_runtime_dir = temp.str("runtime");
    ctx.demo_catalog_path = temp.str("catalog.json");
    write_text(ctx.demo_catalog_path, R"({"schema_version":1,"demos":[
        {"id":"sample","kind":"external","title":"Sample"}
    ]})");
    const auto folder = temp.path / "runtime/demos/sample";
    write_text(folder / "repo/example.py", "sample");

    const auto command = parse({"demo", "remove", "sample", "--json"});
    REQUIRE(command.error.empty());
    std::ostringstream out, err;
    REQUIRE_MESSAGE(run_demo(command, ctx, out, err) == 0, err.str());
    CHECK_FALSE(fs::exists(folder));
    const auto text = out.str();
    caliper_net::Json result;
    std::string error;
    REQUIRE_MESSAGE(caliper_net::Json::parse(text.data(), text.size(), &result, &error), error);
    REQUIRE(result.find("demo_dir"));
    CHECK(result.find("demo_dir")->as_string() == folder.string());
}
