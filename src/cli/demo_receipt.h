// The demo receipt records the installed revision, accepted terms, downloads and cache paths.
#pragma once

#include "cli/demo_catalog.h"

#include <optional>
#include <utility>

namespace caliper_host {

struct DemoReceipt {
    enum class Use { Install, Launch };

    static DemoReceipt decode(const std::string& raw, Use use);
    static DemoReceipt read(const std::filesystem::path& demo_dir);
    static bool write(const std::filesystem::path& demo_dir, const DemoSpec& demo, const std::string& installed_commit,
                      const std::vector<std::string>& accepted_licenses, bool models_downloaded, std::string* error);

    static std::vector<std::pair<std::string, std::string>> environment(const std::filesystem::path& demo_dir);

    bool present = false;
    std::string id;
    std::optional<std::string> installed_commit;
    std::string pinned_commit;
    std::vector<std::string> accepted_licenses;
    bool models_downloaded = false;
    std::string hf_home;
    std::string torch_home;
};

}  // namespace caliper_host
