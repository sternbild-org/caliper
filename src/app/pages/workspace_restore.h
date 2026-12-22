#pragma once

#include <string>

namespace caliper_host {

struct CommandLine;

std::string landing_workspace(const CommandLine& cl);

// The last demo that the app opened, from the last-demo file of the demos'
// folder, with the file's time as when it opened; none when its workspace is
// gone (launch_choice, recent_workspaces.h).
struct LastDemo;
LastDemo last_demo(const std::string& demo_root);
#if CALIPER_WITH_BUILDER
void remember_demo_workspace(const std::string& id);
#endif

}  // namespace caliper_host
