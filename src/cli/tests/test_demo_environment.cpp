// A demo uses the interpreter and both model caches under its own directory.
#include "cli/demo_environment.h"

#include <doctest/doctest.h>

TEST_CASE("the Python environment keeps both model caches with the demo") {
    namespace fs = std::filesystem;
    const fs::path folder("example");
    const caliper_host::DemoEnvironment environment(folder, {}, {}, {}, {});
    CHECK(environment.python() == folder / "venv" / "bin" / "python");
    const auto variables = environment.variables();
    REQUIRE(variables.size() == 2);
    CHECK(variables[0] == std::make_pair(std::string("HF_HOME"), (folder / "models" / "hf").string()));
    CHECK(variables[1] == std::make_pair(std::string("TORCH_HOME"), (folder / "models" / "torch").string()));
}
