// Background processes on macOS (background_process.h).
#include "app/platform/background_process.h"

#import <AppKit/AppKit.h>

namespace caliper_host {

void use_background_activation_policy() {
    @autoreleasepool {
        // An executable outside an app bundle starts with this policy already;
        // setting it says so explicitly and undoes a library that changed it.
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    }
}

bool background_activation_policy_active() {
    @autoreleasepool {
        return NSApp != nil &&
               [NSApp activationPolicy] == NSApplicationActivationPolicyProhibited;
    }
}

bool has_window_server() {
    CFDictionaryRef session = CGSessionCopyCurrentDictionary();
    if (!session) return false;
    CFRelease(session);
    return true;
}

} // namespace caliper_host
