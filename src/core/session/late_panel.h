#pragma once
// A panel whose source is behind the run. The app window finds it for each build of the app, thus this header needs no
// part of the session.

#include <chrono>
#include <cstdint>
#include <map>
#include <string>

namespace caliper_builder {

// As the freshness rule of the app window finds it.
struct LatePanel {
    std::int64_t step = 0;                             // of the newest data of the late source
    std::chrono::steady_clock::time_point arrived{};   // when that data arrived, without the time of a pause
    friend bool operator==(const LatePanel& a, const LatePanel& b) { return a.step == b.step && a.arrived == b.arrived; }
};
using LatePanels = std::map<std::string, LatePanel>;   // by panel ID

}  // namespace caliper_builder
