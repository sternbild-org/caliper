#include "app/platform/browser.h"
#include <CoreFoundation/CoreFoundation.h>
#include <CoreServices/CoreServices.h>
namespace caliper_host {
bool open_in_process(const std::string& url, std::string* why) {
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
