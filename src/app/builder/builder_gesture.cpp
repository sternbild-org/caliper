// An empty prefix gives each pane its own group names.
#include "app/builder/builder_gesture.h"

#include <cstdio>
#include <random>

namespace caliper_host {

BuilderGesture::BuilderGesture(const std::string& prefix) : prefix_(prefix) {
    if (prefix_.empty()) {
        std::random_device rd;
        char buf[32];
        std::snprintf(buf, sizeof buf, "builder-%08x", (unsigned)rd());
        prefix_ = buf;
    }
}

std::string BuilderGesture::next_group() { return prefix_ + "-" + std::to_string(++groups_); }

std::string BuilderGesture::group() { return active() ? gesture_group_ : next_group(); }

std::string BuilderGesture::merge_key(const std::string& merge) const {
    if (!active() || merge.empty()) return {};
    return prefix_ + "." + gesture_what_ + "." + merge;
}

void BuilderGesture::begin(const std::string& what) {
    if (gesture_what_ == what && !gesture_group_.empty()) return;
    gesture_group_ = next_group();
    gesture_what_ = what;
}

void BuilderGesture::end() {
    gesture_group_.clear();
    gesture_what_.clear();
}

}  // namespace caliper_host
