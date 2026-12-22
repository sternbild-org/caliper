#pragma once
// ============================================================================
// open_url.h: hands a link of Caliper API's browser viewer to the person's
// default browser, for the blueprint page's Open in browser action (src/app/application/api.cpp).
//
// It takes only a BrowserLink (src/app/api/app_api.h), which AppApi::browser_link()
// alone makes, so nothing else can reach the browser through it. The link
// carries a single-use launch code, thus it never goes on a command line,
// where every local user can read it: macOS opens it in this process through
// Launch Services (LSOpenCFURLRef), with no child process, and the other
// platforms refuse in this beta. The call does not wait for the browser.
// ============================================================================
#include <string>
#include <vector>

namespace caliper_host {

class BrowserLink;

// Starts argv[0] (an absolute path on macOS, looked up on PATH elsewhere)
// without waiting for it, with only the standard descriptors, each on
// /dev/null (POSIX_SPAWN_CLOEXEC_DEFAULT on macOS, closefrom on glibc), the
// default signal mask and dispositions, in a process group of its own; it is
// reaped off the calling thread. False, with the reason, when it cannot be
// started. Not on Windows.
bool spawn_detached(const std::vector<std::string>& argv, std::string* why);

// Opens `link` in the default browser; false, with the reason, when the
// browser cannot be started or the platform is not macOS.
bool open_in_default_browser(const BrowserLink& link, std::string* why);

// What open_in_default_browser() hands the link to. A test sets its own,
// since the system's would open the person's browser; nullptr goes back to
// the system's.
using UrlOpener = bool (*)(const BrowserLink& link, std::string* why);
void set_url_opener(UrlOpener opener);

}  // namespace caliper_host
