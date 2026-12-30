// Collect the host facts that all page status bars share.
// Each page appends its own items. The frame thread sets and reads the providers.
#pragma once

#include "runtime/ui/window_bars.h"

#include <functional>
#include <string>
#include <vector>

// Status-bar items every page shares (VS Code status bar): the backend,
// uppercased, then the device name, the flag and the note below. The items of
// the page follow.
std::vector<caliper_ui::StatusItem> host_status_items(const char* renderer_name);
// A fact of the app's that every page's status bar shows after the machine,
// such as the address of Caliper API while it runs; "" shows nothing.
void set_host_status_note(std::function<std::string()> note);
// A setting that every page's status bar shows in the accent while it is on,
// such as an agent's Allow all mode; "" shows nothing.
void set_host_status_flag(std::function<std::string()> flag);
