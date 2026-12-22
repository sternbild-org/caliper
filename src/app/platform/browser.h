#pragma once
#include <string>

namespace caliper_host {
// Pass the launch code directly to the browser. No command line may contain it.
bool open_in_process(const std::string& url, std::string* why);
}
