// First launch probes a disposable Linux prefix with a local installer stub.
#include "cli/tests/setup_support.h"

TEST_CASE("cli setup: first launch needs no command setup for an executable Linux package") {
    TempDir t("first-launch");
    const fs::path home = t.path / "home";
    const fs::path prefix = home / "tools";
    const fs::path runtime = prefix / "share" / "caliper";
    const fs::path installer = runtime / "install.sh";
    const fs::path command = prefix / "bin" / "caliper";
    write_text(installer, "#!/bin/sh\nexit 0\n", true);
    write_text(command, "#!/bin/sh\nexit 0\n");

    const auto probe = [&] {
        return probe_setup_environment(runtime.string(), installer.string(), home.string());
    };
    const auto incomplete = probe();
    CHECK_FALSE(incomplete.has_cli);
    CHECK(build_cli_install_argv(incomplete) == std::vector<std::string>{"/bin/sh", installer.string(), "--cli-only"});

    fs::permissions(command, fs::perms::owner_exec, fs::perm_options::add);
    const auto installed = probe();
    CHECK(installed.has_cli);
    CHECK(installed.profile_path.empty());
    CHECK(cli_setup_change_summary(installed) == "~/tools/bin/caliper");
    CHECK(build_cli_install_argv(installed).empty());
    CHECK(build_runtime_install_argv(installed) ==
          std::vector<std::string>{"/bin/sh", installer.string(), "--runtime-only"});
}

TEST_CASE("cli setup: first launch offers the package profile repair only until the login path changes") {
    TempDir t("first-launch-profile");
    const fs::path home = t.path / "home";
    const fs::path runtime = home / "tools" / "share" / "caliper";
    const fs::path installer = runtime / "install.sh";
    write_text(home / "tools" / "bin" / "caliper", "#!/bin/sh\nexit 0\n", true);
    write_text(installer, R"(#!/bin/sh
[ "$1" = --cli-profile ] || exit 1
if [ ! -f "$0.ready" ]; then printf '%s\n' "${0%/tools/share/caliper/install.sh}/.profile"; fi
)", true);

    const auto probe = [&] {
        return probe_setup_environment(runtime.string(), installer.string(), home.string());
    };
    const auto pending = probe();
    CHECK_FALSE(pending.has_cli);
    CHECK(pending.profile_path == (home / ".profile").string());
    CHECK(cli_setup_change_summary(pending) == "Adds ~/tools/bin to PATH in ~/.profile.");
    CHECK(build_cli_install_argv(pending) == std::vector<std::string>{"/bin/sh", installer.string(), "--cli-only"});

    write_text(installer.string() + ".ready", "");
    const auto ready = probe();
    CHECK(ready.has_cli);
    CHECK(ready.profile_path.empty());
    CHECK(build_cli_install_argv(ready).empty());
}
