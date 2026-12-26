// The demo environment selects the interpreter and installs the packages for one demo.
#pragma once

#include "cli/cli_demo.h"

#include <filesystem>
#include <utility>

namespace caliper_host {

std::string find_managed_python_for_runtime(const std::string& override_runtime_dir, const std::string& runtime_dir);

class DemoEnvironment {
public:
    DemoEnvironment(const std::filesystem::path& folder, const std::string& runtime, const std::string& uv,
                    const std::string& managed, const std::string& wheel)
        : demo_dir(folder), venv_dir(folder / "venv"), demo_python(venv_dir / "bin" / "python"),
          runtime_dir(runtime), uv_exe(uv), managed_python(managed), bundled_wheel(wheel) {}

    const std::filesystem::path& python() const { return demo_python; }
    std::vector<std::pair<std::string, std::string>> variables() const;
    bool create(const DemoSpec& demo, const DemoInstallOptions& opts, std::ostream& out, std::ostream& err) const;
    bool install_packages(const DemoSpec& demo, const DemoInstallOptions& opts, std::ostream& out, std::ostream& err) const;

private:
    std::filesystem::path demo_dir;
    std::filesystem::path venv_dir;
    std::filesystem::path demo_python;
    std::string runtime_dir;
    std::string uv_exe;
    std::string managed_python;
    std::string bundled_wheel;
};

}  // namespace caliper_host
