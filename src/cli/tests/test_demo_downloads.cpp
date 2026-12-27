// An update without model downloads retains the previous record.
#include "cli/demo_downloads.h"

#include <doctest/doctest.h>

#include <sstream>

TEST_CASE("an update without models retains the previous download record") {
    using namespace caliper_host;
    DemoSpec demo;
    demo.downloads.emplace_back().kind = "file";
    DemoInstallOptions options;
    options.no_models = true;
    const DemoEnvironment environment("demo", {}, {}, {}, {});
    std::ostringstream out, err;
    DemoDownloads update(demo, "demo", true);
    DemoDownloads fresh(demo, "demo", false);
    REQUIRE(update.run(environment, options, out, err));
    REQUIRE(fresh.run(environment, options, out, err));
    CHECK(update.complete());
    CHECK_FALSE(fresh.complete());
    CHECK(out.str().empty());
    CHECK(err.str().empty());
}
