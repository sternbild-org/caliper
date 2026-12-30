// Keep the latest entries and find the last event for the status bar.
#include "app/pages/landing_event_log.h"

#include <chrono>
#include <cstddef>
#include <utility>

namespace {

constexpr size_t kLogCap = 500;   // the log keeps the latest lines only

}  // namespace

double LandingEventLog::now_epoch() {
    using clock = std::chrono::system_clock;
    return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}

void LandingEventLog::append(Line line) {
    lines_.push_back(std::move(line));
    if (lines_.size() > kLogCap)
        lines_.erase(lines_.begin(),
                     lines_.begin() + (std::ptrdiff_t)(lines_.size() - kLogCap));
}

const LandingEventLog::Line* LandingEventLog::newest_event() const {
    for (auto it = lines_.rbegin(); it != lines_.rend(); ++it)
        if (it->kind == Kind::event) return &*it;
    return nullptr;
}
