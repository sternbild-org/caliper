#include "cli/tests/setup_support.h"

#include <cerrno>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
struct ScopedEnvVar {
    std::string name;
    bool had_value = false;
    std::string prev_value;

    explicit ScopedEnvVar(const char* key) : name(key) {
        if (const char* v = std::getenv(key)) {
            had_value = true;
            prev_value = v;
        }
    }
    void unset() { ::unsetenv(name.c_str()); }
    void set(const std::string& v) { ::setenv(name.c_str(), v.c_str(), 1); }
    ~ScopedEnvVar() {
        if (had_value) {
            ::setenv(name.c_str(), prev_value.c_str(), 1);
        } else {
            ::unsetenv(name.c_str());
        }
    }
};
}  // namespace

TEST_CASE("cli setup: tool status with SIGCHLD ignored at launch") {
    const char* exe = std::getenv(caliper_env::kTestCaliperExe);
    if (!exe || !*exe) {
        MESSAGE("CALIPER_TEST_CALIPER_EXE is not set: run the ctest entry caliper_cli_child_status");
        return;
    }
    TempDir t("tool-status");
    ScopedEnvVar data(caliper_env::kDataDir);
    data.set(t.path.string());
    write_text(t.str("venv/bin/python"), "#!/bin/sh\nexit 0\n", true);
    struct sigaction ignore {};
    ignore.sa_handler = SIG_IGN;
    sigemptyset(&ignore.sa_mask);
    for (int code : {3, 0}) {
        CAPTURE(code);
        write_text(t.str("bin/uv"), "#!/bin/sh\necho $1 >> \"$CALIPER_DATA_DIR/calls\"\nexit " +
                   std::to_string(code) + "\n", true);
        // Only the process that starts the CLI ignores SIGCHLD. This test must collect the CLI status.
        const pid_t pid = ::fork();
        REQUIRE(pid >= 0);
        if (pid == 0) {
            if (::sigaction(SIGCHLD, &ignore, nullptr) != 0) ::_exit(126);
            ::execl(exe, exe, "setup", "torch", static_cast<char*>(nullptr));
            ::_exit(127);
        }
        int status = 0;
        pid_t result;
        do {
            result = ::waitpid(pid, &status, 0);
        } while (result < 0 && errno == EINTR);
        REQUIRE(result == pid);
        REQUIRE(WIFEXITED(status));
        CHECK(WEXITSTATUS(status) == (code == 0 ? 0 : 1));
    }
    CHECK(read_lines(t.str("calls")) == std::vector<std::string>{"pip", "pip"});
}

TEST_CASE("cli setup: probe_setup_environment detects CLI symlink states and overrides") {
    TempDir t("cli-link");
    const fs::path rt = t.path / "rt";
    const fs::path home = t.path / "home";
    const fs::path installer = t.path / "Resources" / "install.sh";
    const fs::path nonexec_installer = t.path / "Resources" / "install-nonexec.sh";
    const fs::path cli_link = home / ".local" / "bin" / "caliper";
    const fs::path real_bin = t.path / "app" / "caliper";

    fs::create_directories(rt);
    fs::create_directories(cli_link.parent_path());
    write_text(installer, "#!/bin/sh\nexit 0\n", true);
    write_text(nonexec_installer, "#!/bin/sh\nexit 0\n", false);

    // Missing CLI link -> has_cli == false.
    const SetupEnvironmentState s_missing =
        probe_setup_environment(rt.string(), installer.string(), home.string());
    CHECK(s_missing.installer_script == installer.string());
    CHECK(s_missing.home_dir == home.string());
    CHECK(s_missing.cli_link_path == cli_link.string());
    CHECK(s_missing.profile_path == (home / ".zprofile").string());
    CHECK_FALSE(s_missing.has_cli);
    CHECK_FALSE(s_missing.has_python);

    // Non-executable installer override is rejected.
    const SetupEnvironmentState s_nonexec =
        probe_setup_environment(rt.string(), nonexec_installer.string(), home.string());
    CHECK(s_nonexec.installer_script.empty());

    // Broken symlink -> has_cli == false.
    fs::create_symlink(t.path / "does-not-exist", cli_link);
    const SetupEnvironmentState s_broken =
        probe_setup_environment(rt.string(), installer.string(), home.string());
    CHECK_FALSE(s_broken.has_cli);

    // Valid symlink to an executable binary -> has_cli == true.
    write_text(real_bin, "#!/bin/sh\nexit 0\n", true);
    fs::remove(cli_link);
    fs::create_symlink(real_bin, cli_link);
    const SetupEnvironmentState s_valid =
        probe_setup_environment(rt.string(), installer.string(), home.string());
    CHECK(s_valid.has_cli);
    CHECK(s_valid.cli_link_path == cli_link.string());
}

TEST_CASE("cli setup: probe_setup_environment and run_setup report probed modules and paths") {
    TempDir t("probe");
    const fs::path py = t.path / "venv" / "bin" / "python";
    const fs::path uv = t.path / "bin" / "uv";
    const fs::path wheel = t.path / "wheels" / "caliper-0.1.0-py3-none-any.whl";

    write_text(
        py,
        "#!/bin/sh\n"
        "printf '{\"caliper\":true,\"caliper.agent\":true,\"torch\":true,\"torchvision\":false,"
        "\"transformers\":false,\"transformer_lens\":false,\"sae_lens\":false,\"nnsight\":false,"
        "\"circuit_tracer\":false,\"anywidget\":true}\\n'\n",
        true);
    write_text(uv, "#!/bin/sh\nexit 0\n", true);
    write_text(wheel, "wheel bytes");

    const SetupEnvironmentState state = probe_setup_environment(t.path.string());
    CHECK(state.runtime_dir == t.path.string());
    CHECK(state.has_python);
    CHECK(state.python_exe == py.string());
    CHECK(state.uv_exe == uv.string());
    CHECK(state.bundled_wheel == wheel.string());
    CHECK(state.has_caliper);
    CHECK(state.has_agent);
    REQUIRE(state.features.size() == 4);
    CHECK(state.features[0].id == "torch");
    CHECK(state.features[0].installed);
    CHECK(state.features[1].id == "examples");
    CHECK_FALSE(state.features[1].installed);
    CHECK(state.features[2].id == "interp");
    CHECK_FALSE(state.features[2].installed);
    CHECK(state.features[3].id == "notebook");
    CHECK(state.features[3].installed);

    CliContext ctx;
    ctx.setup_runtime_dir = t.path.string();

    const RunResult r_py = run_cli({"setup", "--python"}, ctx);
    CHECK(r_py.code == 0);
    CHECK(r_py.out == py.string() + "\n");
    CHECK(r_py.err.empty());

    const RunResult r_list = run_cli({"setup", "--list"}, ctx);
    CHECK(r_list.code == 0);
    CHECK(r_list.err.empty());
    CHECK(r_list.out.find("runtime") != std::string::npos);
    CHECK(r_list.out.find(t.path.string()) != std::string::npos);
    CHECK(r_list.out.find("python") != std::string::npos);
    CHECK(r_list.out.find(py.string()) != std::string::npos);
    CHECK(r_list.out.find("agent") != std::string::npos);
    CHECK(r_list.out.find("torch") != std::string::npos);
    CHECK(r_list.out.find("examples") != std::string::npos);
    CHECK(r_list.out.find("interp") != std::string::npos);
    CHECK(r_list.out.find("notebook") != std::string::npos);
    CHECK(r_list.out.find("installed") != std::string::npos);
    CHECK(r_list.out.find("not installed") != std::string::npos);

    const RunResult r_json = run_cli({"setup", "--json"}, ctx);
    CHECK(r_json.code == 0);
    CHECK(r_json.err.empty());
    caliper_net::Json j;
    std::string parse_err;
    REQUIRE_MESSAGE(caliper_net::Json::parse(r_json.out.data(), r_json.out.size(), &j, &parse_err), parse_err);
    REQUIRE(j.is_object());
    CHECK(j.find("runtime_dir")->as_string() == t.path.string());
    CHECK(j.find("python")->as_string() == py.string());
    CHECK(j.find("uv")->as_string() == uv.string());
    CHECK(j.find("caliper")->as_bool());
    CHECK(j.find("agent")->as_bool());
    const caliper_net::Json* feats = j.find("features");
    REQUIRE(feats != nullptr);
    REQUIRE(feats->size() == 4);
    CHECK(feats->at(0).find("id")->as_string() == "torch");
    CHECK(feats->at(0).find("installed")->as_bool());
    CHECK(feats->at(1).find("id")->as_string() == "examples");
    CHECK_FALSE(feats->at(1).find("installed")->as_bool());
    CHECK(feats->at(2).find("id")->as_string() == "interp");
    CHECK_FALSE(feats->at(2).find("installed")->as_bool());
    CHECK(feats->at(3).find("id")->as_string() == "notebook");
    CHECK(feats->at(3).find("installed")->as_bool());

    // Missing runtime reports not-found cleanly.
    TempDir empty("probe-empty");
    const SetupEnvironmentState missing = probe_setup_environment(empty.path.string());
    CHECK_FALSE(missing.has_python);
    CHECK_FALSE(missing.has_caliper);
    CHECK_FALSE(missing.has_agent);
    REQUIRE(missing.features.size() == 4);
    for (const auto& f : missing.features) CHECK_FALSE(f.installed);

    CliContext missing_ctx;
    missing_ctx.setup_runtime_dir = empty.path.string();
    const RunResult r_missing_py = run_cli({"setup", "--python"}, missing_ctx);
    CHECK(r_missing_py.code == 1);
    CHECK(r_missing_py.out.empty());
    CHECK(r_missing_py.err.find("private Python environment not found") != std::string::npos);
}

TEST_CASE("cli setup: run_setup installs notebook via mock uv with UV_PYTHON_INSTALL_DIR") {
    TempDir t("install");
    const fs::path py = t.path / "venv" / "bin" / "python";
    const fs::path uv = t.path / "bin" / "uv";
    const fs::path log_file = t.path / "uv_invocations.txt";

    write_text(py, "#!/bin/sh\nprintf '{}'\n", true);
    write_text(
        uv,
        "#!/bin/sh\n"
        "log=\"" + log_file.string() + "\"\n"
        "printf 'UV_PYTHON_INSTALL_DIR=%s\\n' \"$UV_PYTHON_INSTALL_DIR\" > \"$log\"\n"
        "for a in \"$@\"; do\n"
        "  printf 'ARG=%s\\n' \"$a\" >> \"$log\"\n"
        "done\n"
        "printf 'mock-uv-stdout\\n'\n"
        "printf 'mock-uv-stderr\\n' >&2\n"
        "exit 0\n",
        true);

    ScopedEnvVar uv_py_dir("UV_PYTHON_INSTALL_DIR");
    uv_py_dir.unset();

    CliContext ctx;
    ctx.setup_runtime_dir = t.path.string();

    // Without a bundled wheel: passes deduplicated requirement ("anywidget").
    const RunResult r_raw = run_cli({"setup", "notebook"}, ctx);
    CHECK(r_raw.code == 0);
    CHECK(r_raw.out.find("mock-uv-stdout") != std::string::npos);
    CHECK(r_raw.err.find("mock-uv-stderr") != std::string::npos);
    const auto lines_raw = read_lines(log_file);
    CHECK(lines_raw ==
          std::vector<std::string>{
              "UV_PYTHON_INSTALL_DIR=" + (t.path / "python").string(),
              "ARG=pip",
              "ARG=install",
              "ARG=--python",
              "ARG=" + py.string(),
              "ARG=--compile-bytecode",
              "ARG=anywidget",
          });

    // With a bundled wheel: passes <wheel>[notebook].
    const fs::path wheel = t.path / "wheels" / "caliper-0.1.0-py3-none-any.whl";
    write_text(wheel, "wheel bytes");
    const RunResult r_wheel = run_cli({"setup", "notebook"}, ctx);
    CHECK(r_wheel.code == 0);
    const auto lines_wheel = read_lines(log_file);
    CHECK(lines_wheel ==
          std::vector<std::string>{
              "UV_PYTHON_INSTALL_DIR=" + (t.path / "python").string(),
              "ARG=pip",
              "ARG=install",
              "ARG=--python",
              "ARG=" + py.string(),
              "ARG=--compile-bytecode",
              "ARG=--reinstall-package",
              "ARG=caliper",
              "ARG=" + wheel.string() + "[notebook]",
          });

    // When UV_PYTHON_INSTALL_DIR is already set in parent env, preserve it.
    uv_py_dir.set("/custom/uv-python-dir");
    const RunResult r_env = run_cli({"setup", "notebook"}, ctx);
    CHECK(r_env.code == 0);
    const auto lines_env = read_lines(log_file);
    REQUIRE(!lines_env.empty());
    CHECK(lines_env[0] == "UV_PYTHON_INSTALL_DIR=/custom/uv-python-dir");

    // Validation errors when Python or uv is absent.
    SetupEnvironmentState missing_py;
    std::ostringstream out1, err1;
    CHECK(install_setup_features(missing_py, {"notebook"}, out1, err1) == 1);
    CHECK(err1.str() == "caliper: private Python environment not found; run the install script first\n");

    SetupEnvironmentState missing_uv;
    missing_uv.has_python = true;
    missing_uv.python_exe = py.string();
    std::ostringstream out2, err2;
    CHECK(install_setup_features(missing_uv, {"notebook"}, out2, err2) == 1);
    CHECK(err2.str() == "caliper: uv was not found in the runtime folder or on PATH\n");
}

TEST_CASE("cli setup: run_setup --remove probes installed features and invokes uv pip uninstall") {
    TempDir t("remove");
    const fs::path py = t.path / "venv" / "bin" / "python";
    const fs::path uv = t.path / "bin" / "uv";
    const fs::path log_file = t.path / "uv_uninstall.txt";

    write_text(
        py,
        "#!/bin/sh\n"
        "printf '{\"caliper\":true,\"caliper.agent\":true,\"torch\":true,\"torchvision\":true,"
        "\"transformers\":false,\"transformer_lens\":false,\"sae_lens\":false,\"nnsight\":false,"
        "\"circuit_tracer\":false,\"anywidget\":true}\\n'\n",
        true);
    write_text(
        uv,
        "#!/bin/sh\n"
        "log=\"" + log_file.string() + "\"\n"
        "rm -f \"$log\"\n"
        "for a in \"$@\"; do\n"
        "  printf '%s\\n' \"$a\" >> \"$log\"\n"
        "done\n"
        "exit 0\n",
        true);

    CliContext ctx;
    ctx.setup_runtime_dir = t.path.string();

    const RunResult r_ex = run_cli({"setup", "--remove", "examples"}, ctx);
    CHECK(r_ex.code == 0);
    CHECK(r_ex.err.empty());
    CHECK(read_lines(log_file) ==
          std::vector<std::string>{"pip", "uninstall", "--python", py.string(), "torchvision"});

    const RunResult r_torch = run_cli({"setup", "--remove", "torch"}, ctx);
    CHECK(r_torch.code == 0);
    CHECK(r_torch.err.empty());
    CHECK(read_lines(log_file) ==
          std::vector<std::string>{"pip", "uninstall", "--python", py.string(), "torch", "torchvision",
                                   "safetensors", "psutil", "datasets", "transformers", "transformer-lens",
                                   "sae-lens", "nnsight", "circuit-tracer"});

    // Non-zero exit from uv fails with clear diagnostic.
    write_text(uv, "#!/bin/sh\necho 'boom' >&2\nexit 7\n", true);
    const RunResult r_fail = run_cli({"setup", "--remove", "notebook"}, ctx);
    CHECK(r_fail.code == 1);
    CHECK(r_fail.err.find("uv pip uninstall failed with exit status 7") != std::string::npos);

    // Missing Python / uv / unknown feature errors.
    SetupEnvironmentState missing_py;
    std::ostringstream out1, err1;
    CHECK(remove_setup_features(missing_py, {"notebook"}, out1, err1) == 1);
    CHECK(err1.str() == "caliper: private Python environment not found; run the install script first\n");

    SetupEnvironmentState missing_uv;
    missing_uv.has_python = true;
    missing_uv.python_exe = py.string();
    std::ostringstream out2, err2;
    CHECK(remove_setup_features(missing_uv, {"notebook"}, out2, err2) == 1);
    CHECK(err2.str() == "caliper: uv was not found in the runtime folder or on PATH\n");

    SetupEnvironmentState bad_feat = missing_uv;
    bad_feat.uv_exe = uv.string();
    std::ostringstream out3, err3;
    CHECK(remove_setup_features(bad_feat, {"nope"}, out3, err3) == 1);
    CHECK(err3.str().find("unknown feature: nope") != std::string::npos);
}
