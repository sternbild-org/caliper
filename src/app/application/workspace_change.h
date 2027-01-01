// The frame owns the destination and its callback until the old session closes.
#pragma once

#include <functional>

namespace caliper_app {

struct WorkspaceChange {
    enum class Target { project, demo };
    Target target = Target::project;
    std::function<void()> open;

    explicit operator bool() const { return bool(open); }
    bool opening_demo(bool preparing) const { return preparing || (open && target == Target::demo); }

    void apply() {
        open();
        *this = {};
    }
};

}  // namespace caliper_app
