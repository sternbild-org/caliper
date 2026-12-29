// Demo downloads copy local model files and run the download helper for remote files.
#pragma once

#include "cli/demo_environment.h"

#include <string_view>

namespace caliper_host {

extern const std::string_view kDemoDownloadCode;

class DemoDownloads {
public:
    DemoDownloads(const DemoSpec& spec, const std::filesystem::path& folder, bool downloaded)
        : demo(spec), demo_dir(folder), models_downloaded(downloaded) {}

    bool run(const DemoEnvironment& environment, const DemoInstallOptions& opts, std::ostream& out, std::ostream& err);
    bool complete() const { return models_downloaded; }

private:
    bool transfer(const DemoEnvironment& environment, const DemoInstallOptions& opts, std::ostream& out, std::ostream& err);

    const DemoSpec& demo;
    std::filesystem::path demo_dir;
    bool models_downloaded;
};

}  // namespace caliper_host
