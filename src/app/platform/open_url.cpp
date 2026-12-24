// Opening a link of the browser viewer in the default browser (open_url.h).
#include "app/platform/open_url.h"

#include "app/platform/browser.h"

namespace caliper_host {
namespace {

UrlOpener g_opener = nullptr;   // set_url_opener(): a test's

}  // namespace

void set_url_opener(UrlOpener opener) { g_opener = opener; }

bool open_in_default_browser(const BrowserLink& link, std::string* why) {
    return g_opener ? g_opener(link, why) : open_in_process(link, why);
}

}  // namespace caliper_host
