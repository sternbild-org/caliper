// Opening a link of the browser viewer in the default browser (open_url.h).
#include "app/platform/open_url.h"

#include "protocol/caliper_versions.gen.h"
#include "core/names_gen.h"

#include <cctype>
#include <cstring>
#include <string>
#include "app/platform/browser.h"

namespace caliper_host {

bool viewer_link_openable(const std::string& url) {
    static const char kStart[] = "http://127.0.0.1:";
    if (url.size() > 1024 || url.compare(0, sizeof kStart - 1, kStart) != 0) return false;
    size_t i = sizeof kStart - 1;
    const size_t digits = i;
    while (i < url.size() && std::isdigit((unsigned char)url[i])) ++i;
    if (i == digits || i - digits > 5) return false;
    static const char kPage[] = "/" CALIPER_VERSION_HTTP_API_PREFIX "/blueprint?";
    if (url.compare(i, sizeof kPage - 1, kPage) != 0) return false;
    // The query: the token, then at most one instrument, and nothing else.
    std::string query = url.substr(i + sizeof kPage - 1), token, instrument;
    bool has_instrument = false;
    while (!query.empty()) {
        const size_t amp = query.find('&');
        const std::string part = query.substr(0, amp);
        query = amp == std::string::npos ? std::string() : query.substr(amp + 1);
        if (part.rfind("token=", 0) == 0 && token.empty()) {
            token = part.substr(6);
            if (token.empty()) return false;
            for (const char c : token)
                if (!std::isalnum((unsigned char)c) && c != '_' && c != '-') return false;
        } else if (part.rfind("instrument=", 0) == 0 && !has_instrument) {
            has_instrument = true;
            instrument = part.substr(11);
        } else {
            return false;
        }
        if (amp == std::string::npos) break;
    }
    return !token.empty() && (!has_instrument || viewer_instrument_id(instrument));
}

bool viewer_instrument_id(const std::string& id) {
    // The workspace's rule for an instrument id, the blueprint format's: a lower-case
    // letter, then at most 63 lower-case letters, digits, _ or -.
    if (id.empty() || id.size() > 64 || id[0] < 'a' || id[0] > 'z') return false;
    for (const char c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    return true;
}


namespace {

// The link of Open in browser carries a single-use launch code (../api/api_server.h,
// THE BROWSER SESSION), so it never goes on a command line, where every local
// user can read it (ps). macOS opens it in this process through Launch Services,
// which hands it to the browser in an Apple event. Elsewhere the system's way
// to open a link is a command line (xdg-open, a browser's own arguments), thus
// the beta refuses there.

UrlOpener g_opener = nullptr;   // set_url_opener(): a test's

}  // namespace

void set_url_opener(UrlOpener opener) { g_opener = opener; }

bool open_in_default_browser(const std::string& url, std::string* why) {
    if (!viewer_link_openable(url)) {
        if (why) *why = std::string("not a link of ") + std::string(caliper_names::kProductWebTitle);
        return false;
    }
    return g_opener ? g_opener(url, why) : open_in_process(url, why);
}

}  // namespace caliper_host
