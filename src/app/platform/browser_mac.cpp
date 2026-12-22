#include "app/platform/browser.h"
#include "app/api/app_api.h"
#include <CoreFoundation/CoreFoundation.h>
#include <CoreServices/CoreServices.h>
namespace caliper_host {
bool open_in_process(const BrowserLink& link, std::string* why) {
    const std::string& url = link.url();
    CFURLRef ref = CFURLCreateWithBytes(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(url.data()),
                                        static_cast<CFIndex>(url.size()), kCFStringEncodingUTF8, nullptr);
    if (!ref) {
        if (why) *why = "the link is not a URL";
        return false;
    }
    const OSStatus status = LSOpenCFURLRef(ref, nullptr);
    CFRelease(ref);
    if (status != noErr) {
        if (why) *why = "the browser did not open the link (Launch Services error " + std::to_string((int)status) + ")";
        return false;
    }
    return true;
}
}
