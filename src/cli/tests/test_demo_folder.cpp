// Only a new installation can roll back the demo tree.
#include "cli/demo_folder.h"

#include "cli/demo_catalog.h"
#include "cli/tests/demo_support.h"

#include <doctest/doctest.h>

#include <filesystem>
#include <sstream>

TEST_CASE("a failed demo operation removes only a new installation") {
    TempDir temp("rollback");
    const auto runtime = temp.path / "runtime";
    DemoSpec demo;
    demo.id = "sample";
    std::ostringstream err;
    const auto file = runtime / "demos" / demo.id / "repo" / "source.py";

    SUBCASE("new installation") {
        {
            DemoFolder folder(runtime, demo);
            REQUIRE_FALSE(folder.exists());
            REQUIRE_MESSAGE(folder.prepare_install(err), err.str());
            write_text(file, "partial");
        }
        CHECK_FALSE(fs::exists(runtime));
    }

    SUBCASE("update in place") {
        write_text(file, "original");
        {
            const DemoFolder folder(runtime, demo);
            REQUIRE_MESSAGE(folder.prepare_update(err), err.str());
        }
        CHECK(slurp(file) == "original");
    }
}
