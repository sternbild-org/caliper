#pragma once
#include <string>

namespace caliper_host {
class BrowserLink;

// Pass the launch code directly to the browser. No command line may contain it.
bool open_in_process(const BrowserLink& link, std::string* why);
}
