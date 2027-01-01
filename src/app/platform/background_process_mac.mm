// Background processes on macOS (background_process.h).
#include "app/platform/background_process.h"

#include <GLFW/glfw3.h>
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

void disable_background_menu() {
    glfwInitHint(GLFW_COCOA_MENUBAR, GLFW_FALSE);
}

bool has_window_server(const char** error) {
    CFDictionaryRef session = CGSessionCopyCurrentDictionary();
    if (!session) {
        if (error)
            *error = "caliper: this process has no macOS desktop session, so it cannot open a "
                     "window. Log in at the screen of this computer, then start Caliper again.";
        return false;
    }
    CFRelease(session);
    return true;
}

} // namespace caliper_host
