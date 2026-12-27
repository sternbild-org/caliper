// A demo checkout verifies the repository revision for an installation or update.
#pragma once

#include "cli/cli_demo.h"

#include <filesystem>

namespace caliper_host {

std::string find_git_executable();

class DemoCheckout {
public:
    enum class Mode { Install, Update };

    DemoCheckout(const std::string& git, const std::filesystem::path& demo_dir)
        : git_exe(git), repo_dir(demo_dir / "repo") {}

    bool prepare(Mode mode, const DemoSpec& demo, const DemoInstallOptions& opts, std::ostream& out, std::ostream& err);
    const std::string& revision() const { return actual_commit; }
    std::string head() const;

private:
    std::string git_exe;
    std::filesystem::path repo_dir;
    std::string actual_commit;
};

}  // namespace caliper_host
