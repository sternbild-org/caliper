// An external demo without a folder has no installation.
#include "cli/demo_status.h"
#include "cli/tests/demo_support.h"

TEST_CASE("the status probe distinguishes a missing external demo from a built-in demo") {
    TempDir temp("demo-status");
    const auto catalog = temp.str("catalog.json");
    write_text(catalog, R"({"schema_version":1,"demos":[
        {"id":"local","kind":"built in","title":"Local"},
        {"id":"remote","kind":"external","title":"Remote"}
    ]})");
    SetupEnvironmentState setup;
    std::string error;
    const auto state = probe_demos(temp.str("runtime"), catalog, &setup, &error);
    REQUIRE_MESSAGE(state.demos.size() == 2, error);
    CHECK(state.demos[0].status == DemoInstallStatus::BuiltIn);
    CHECK(state.demos[1].status == DemoInstallStatus::NotInstalled);
}
