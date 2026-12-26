// Synthetic former names for test_former_names.cpp, in the form that
// tools/registry/registry.py generates.
#pragma once

#include <array>

namespace caliper_builder::generated {

struct FormerName {
    const char* former;
    const char* name;
};

inline constexpr std::array<FormerName, 2> kFormerNames{{
    {"frame.capture", "capture.frame"},
    {"plot.create", "panel.create"},
}};

}  // namespace caliper_builder::generated
