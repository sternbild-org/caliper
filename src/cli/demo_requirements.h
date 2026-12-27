// Demo requirements check the host version and collect the licenses for an installation.
#pragma once

#include "cli/demo_catalog.h"

#include <iosfwd>

namespace caliper_host {

struct DemoInstallOptions;

bool check_caliper_min(const DemoSpec& demo, const std::string& host_version, std::string* error);
std::vector<std::string> compute_combined_licenses(const DemoSpec& spec);
bool check_or_prompt_licenses(const DemoSpec& demo, const std::vector<std::string>& required_licenses,
                              const DemoInstallOptions& opts, std::ostream& out, std::ostream& err);
std::string join_demo_strings(const std::vector<std::string>& items, const char* sep);

}  // namespace caliper_host
