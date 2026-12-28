// An existing installation takes precedence over a request for terms.
#include "cli/demo_install.h"

#include "cli/cli_demo.h"
#include "cli/tests/demo_support.h"

#include <doctest/doctest.h>

#include <sstream>
#include <string>

TEST_CASE("a second installation preserves the demo and consumes no input") {
    TempDir temp("existing-install");
    const auto file = temp.path / "runtime/demos/sample/repo/example.py";
    write_text(file, "original");
    std::istringstream answer("no\n");
    DemoInstallOptions options;
    options.override_catalog_path = temp.str("catalog.json");
    options.override_runtime_dir = temp.str("runtime");
    options.input = &answer;
    options.input_is_tty = true;
    write_text(options.override_catalog_path, R"({"schema_version":1,"demos":[
        {"id":"sample","kind":"external","title":"Sample","repository":"local","commit":"abc","license":"MIT"}
    ]})");

    std::ostringstream out, err;
    CHECK(install_demo("sample", options, out, err) == 1);
    CHECK(err.str().find(temp.str("runtime/demos/sample")) != std::string::npos);
    CHECK(answer.peek() == 'n');
    CHECK(out.str().empty());
    CHECK(slurp(file) == "original");
}
