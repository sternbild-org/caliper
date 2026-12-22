#include "app/platform/browser.h"
namespace caliper_host {
bool open_in_process(const std::string& url, std::string* why) {
    (void)url;
    if (why)
        *why = "Open in browser runs on macOS only: here the link would reach the browser on a command line, which "
               "other programs can read";
    return false;
}
}
