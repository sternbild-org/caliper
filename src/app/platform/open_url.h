#pragma once
// ============================================================================
// open_url.h: hands a link of Caliper API's browser viewer to the person's
// default browser, for the blueprint page's Open in browser action (src/app/application/api.cpp).
//
// Only a link of this machine's loopback API is opened:
// http://127.0.0.1:<port>/v0/blueprint?..., of the characters a link of the
// viewer holds, so nothing else can reach the browser through it. The link
// carries a single-use launch code, thus it never goes on a command line,
// where every local user can read it. macOS opens it in this process through
// Launch Services (LSOpenCFURLRef), with no child process. Linux opens a link
// from a command line (xdg-open), thus the link goes into a redirect page that
// only the person can read, and the command line holds only the page's path,
// as Jupyter Server does (ServerApp.use_redirect_file, its default). Windows
// refuses in this beta. The call does not wait for the browser.
// ============================================================================
#include <string>
#include <vector>

namespace caliper_host {

// True for a link of the browser viewer on loopback (see above): its query
// is the token, of [A-Za-z0-9_-], at most one instrument, which
// viewer_instrument_id() takes, and at most one audio=1, and nothing else.
bool viewer_link_openable(const std::string& url);

// True for an id a link of the viewer may name, by the workspace's rule for
// an instrument id (the blueprint format's): a lower-case letter, then at most 63
// lower-case letters, digits, _ or -. So never "." or "..".
bool viewer_instrument_id(const std::string& id);

// Starts argv[0] (an absolute path on macOS, looked up on PATH elsewhere)
// without waiting for it, with only the standard descriptors, each on
// /dev/null (POSIX_SPAWN_CLOEXEC_DEFAULT on macOS, closefrom on glibc), the
// default signal mask and dispositions, in a process group of its own; it is
// reaped off the calling thread. False, with the reason, when it cannot be
// started. Not on Windows.
bool spawn_detached(const std::vector<std::string>& argv, std::string* why);

// A separate redirect page for each app process on Linux. Other platforms need no file.
std::string browser_redirect_page();

// Opens `url` in the default browser; false, with the reason, when the link
// is not one viewer_link_openable() takes, the redirect page cannot be
// written, the browser cannot be started, or the platform is Windows. On
// Linux the link goes into the redirect page at `redirect`, an absolute path
// in a folder of the person, and the browser gets the page's file URL. Each
// link replaces the page, and the app removes it as it quits. Other platforms
// write no page.
bool open_in_default_browser(const std::string& url, const std::string& redirect, std::string* why);

// The redirect page of `url`, a link that viewer_link_openable() takes: it
// goes to the link at once, and shows the link when the browser does not.
std::string redirect_page_text(const std::string& url);

// The file URL of the absolute path `path`, with each byte but
// [A-Za-z0-9._~/-] percent-encoded.
std::string file_url(const std::string& path);

// What open_in_default_browser() hands a checked link to, on Linux the file
// URL of its redirect page. A test sets its own, since the system's would
// open the person's browser; nullptr goes back to the system's.
using UrlOpener = bool (*)(const std::string& url, std::string* why);
void set_url_opener(UrlOpener opener);

}  // namespace caliper_host
