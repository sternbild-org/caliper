// Refuse a launch that would expose the link in the process arguments.
// The caller owns the optional diagnostic. No launch state is shared.
#include "app/platform/browser.h"
namespace caliper_host {
bool open_in_process(const BrowserLink& link, std::string* why) {
    (void)link;
    if (why)
        *why = "Open in browser runs on macOS only: here the link would reach the browser on a command line, which "
               "other programs can read";
    return false;
}
}
