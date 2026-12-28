// The Python launcher records the first import and later imports in separate logs.
#include "app/alive/load_log.h"
#include "protocol/platform/paths.h"
#include "support/alive/log_files.h"

#include <doctest/doctest.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#include <spawn.h>
#include <sys/wait.h>

namespace {
using namespace alive_test;
using namespace caliper_alive;
int run_python_script(const std::string& python_exe,
                      const std::string& script,
                      const std::vector<std::pair<std::string, std::string>>& env_overrides) {
    std::vector<std::string> env_storage;
    if (char** environ = caliper::platform::environment()) {
        for (char** p = environ; *p; ++p) {
            const std::string entry(*p);
            const std::size_t eq = entry.find('=');
            const std::string key = (eq == std::string::npos) ? entry : entry.substr(0, eq);
            bool overridden = false;
            for (const auto& kv : env_overrides) {
                if (kv.first == key) {
                    overridden = true;
                    break;
                }
            }
            if (!overridden) env_storage.push_back(entry);
        }
    }
    for (const auto& kv : env_overrides) {
        env_storage.push_back(kv.first + "=" + kv.second);
    }

    std::vector<char*> envp;
    envp.reserve(env_storage.size() + 1);
    for (std::string& s : env_storage) envp.push_back(s.data());
    envp.push_back(nullptr);

    std::string arg0 = python_exe;
    std::string arg1 = "-c";
    std::string arg2 = script;
    char* argv[] = {arg0.data(), arg1.data(), arg2.data(), nullptr};

    pid_t pid = 0;
    const int rc = posix_spawn(&pid, python_exe.c_str(), nullptr, nullptr, argv, envp.data());
    if (rc != 0) return -rc;

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}
}  // namespace

TEST_CASE("alive launch log: the Python stage recorder distinguishes first and later imports") {
    const std::string py_exe = CALIPER_ALIVE_TEST_PYTHON;
    const std::string py_path = CALIPER_ALIVE_PYTHONPATH;
    if (!py_exe.empty() && fs::exists(fs::u8path(py_exe))) {
        const fs::path tmp = fresh_test_dir("python-launch");
        const fs::path fake_site = tmp / "fake_site";
        const fs::path data_dir = tmp / "isolated_data_dir";
        const fs::path log1 = tmp / "py_launch1.tsv";
        const fs::path log2 = tmp / "py_launch2.tsv";

        write_bytes(fake_site / "torch" / "lib" / "libtorch_cpu.dylib", "fake-macho-v1");
        write_bytes(fake_site / "torch" / "__init__.py", "FAKE_TORCH = True\n");

        const std::string script =
            "import os, sys, time\n"
            "sys.path.insert(0, os.environ['ALIVE_TEST_FAKE_SITE'])\n"
            "import caliper._load_stages as ls\n"
            "rec = ls.LaunchStageRecorder(platform_override='darwin')\n"
            "rec.record_python_ready()\n"
            "rec.install_torch_import_hook()\n"
            "import torch\n"
            "assert getattr(torch, 'FAKE_TORCH', False)\n"
            "with rec.device_warmup('mps'):\n"
            "    pass\n"
            "t_gpu = time.monotonic_ns()\n"
            "rec.record_gpu_programs_installed(3, t_gpu)\n"
            "rec.record_first_step(1, t_gpu)\n";

        // Launch 1: fresh CALIPER_DATA_DIR -> first_launch=1 and stamp created.
        const int rc1 = run_python_script(
            py_exe, script,
            {{"PYTHONPATH", py_path},
             {"ALIVE_TEST_FAKE_SITE", fake_site.u8string()},
             {"CALIPER_DATA_DIR", data_dir.u8string()},
             {"CALIPER_LOAD_LOG", log1.u8string()}});
        REQUIRE(rc1 == 0);
        REQUIRE(fs::exists(data_dir / "torch-verified.json"));

        // Verify active first-launch banner by feeding lines incrementally up to torch_import.begin.
        const std::string text1 = read_text(log1);
        std::istringstream ss1(text1);
        std::string line;
        LaunchLog host_log1;
        bool saw_first_launch_banner = false;
        while (std::getline(ss1, line)) {
            REQUIRE(host_log1.ingest_tsv_line(line));
            if (host_log1.first_launch_scan_active()) {
                const std::int64_t t_mid = host_log1.stage(LaunchStageKey::pytorch_import).start_ns + 4'800'000'000LL;
                CHECK(host_log1.one_line_summary(t_mid).find("macOS is verifying PyTorch (first launch only)") !=
                      std::string::npos);
                saw_first_launch_banner = true;
            }
        }
        CHECK(saw_first_launch_banner);
        CHECK(host_log1.complete());
        CHECK(host_log1.stage(LaunchStageKey::gpu_programs).detail == "3 programs");

        // Launch 2: same inode + existing verification stamp -> first_launch=0 -> "PyTorch import".
        const int rc2 = run_python_script(
            py_exe, script,
            {{"PYTHONPATH", py_path},
             {"ALIVE_TEST_FAKE_SITE", fake_site.u8string()},
             {"CALIPER_DATA_DIR", data_dir.u8string()},
             {"CALIPER_LOAD_LOG", log2.u8string()}});
        REQUIRE(rc2 == 0);

        const std::string text2 = read_text(log2);
        std::istringstream ss2(text2);
        LaunchLog host_log2;
        bool saw_plain_torch_import = false;
        while (std::getline(ss2, line)) {
            REQUIRE(host_log2.ingest_tsv_line(line));
            if (host_log2.stage(LaunchStageKey::pytorch_import).state == LaunchStageState::active) {
                CHECK_FALSE(host_log2.first_launch_scan_active());
                CHECK(host_log2.stage(LaunchStageKey::pytorch_import).label == "PyTorch import");
                saw_plain_torch_import = true;
            }
        }
        CHECK(saw_plain_torch_import);
        CHECK(host_log2.complete());
        CHECK_FALSE(host_log2.first_launch_torch());
    }
}
