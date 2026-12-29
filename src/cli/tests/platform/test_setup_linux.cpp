// Checks that setup finds the CLI inside a Linux package prefix.
#include "cli/tests/setup_support.h"

TEST_CASE("cli setup: probe_setup_environment finds the CLI of a Linux package prefix") {
    // tools/package/install_linux_package.sh --prefix: the app is also the CLI, with no link in ~/.local/bin.
    TempDir t("linux-prefix");
    const fs::path prefix = t.path / "opt" / "caliper";
    const fs::path installer = prefix / "share" / "caliper" / "install.sh";
    const fs::path app = prefix / "bin" / "caliper";
    const fs::path home = t.path / "home";
    fs::create_directories(home);
    write_text(installer, "#!/bin/sh\nexit 0\n", true);
    write_text(app, "#!/bin/sh\nexit 0\n", true);

    const SetupEnvironmentState state =
        probe_setup_environment((t.path / "rt").string(), installer.string(), home.string());
    CHECK(state.cli_link_path == app.string());
    CHECK(state.has_cli);
}
