// The session and browser mirror use the same cursor over sorted steps.
// The caller owns the cursor and serializes access. Out-of-range requests
// use the nearest available step.
#include "core/session/history.h"

#include <algorithm>
#include <cmath>

namespace caliper_builder {

std::int64_t nearest_kept_step(const KeptSteps& all, std::int64_t step) {
    if (all.empty()) return step;
    const auto hi = std::lower_bound(all.begin(), all.end(), step);
    if (hi == all.end()) return all.back();
    if (*hi == step || hi == all.begin()) return *hi;
    // The two distances fit in unsigned 64-bit values for any two stamps.
    const std::int64_t below = *(hi - 1);
    const std::uint64_t down = static_cast<std::uint64_t>(step) - static_cast<std::uint64_t>(below);
    const std::uint64_t up = static_cast<std::uint64_t>(*hi) - static_cast<std::uint64_t>(step);
    return down <= up ? below : *hi;
}

void cursor_set(const KeptSteps& kept, const CursorState& wanted, CursorState* cursor, double* play) {
    CursorState& c = *cursor;
    // Steps a second, 0.1 to 1,000, as at open (design/instrument-interface.md, the transport's `speed`).
    c.speed = std::clamp(std::isfinite(wanted.speed) ? wanted.speed : c.speed, 0.1, 1000.0);
    *play = 0;
    if (wanted.live) {
        c.live = true;
        c.playing = false;
        c.step = c.latest;
    } else {
        c.live = false;
        c.playing = wanted.playing;
        c.step = nearest_kept_step(kept, wanted.step);
    }
}

void cursor_step(const KeptSteps& all, std::int64_t count, CursorState* cursor, double* play) {
    CursorState& c = *cursor;
    if (all.empty() || count == 0) return;
    const std::int64_t n = (std::int64_t)all.size();
    std::int64_t target;
    if (count < 0) {
        const std::int64_t lo = std::lower_bound(all.begin(), all.end(), c.step) - all.begin();
        target = std::max<std::int64_t>(0, lo + count);
    } else {
        const std::int64_t up = std::upper_bound(all.begin(), all.end(), c.step) - all.begin();
        // Limit the count before the sum because a direct history call can pass INT64_MAX.
        target = up + std::min(count, n - up) - 1;
    }
    c.live = false;
    c.playing = false;
    *play = 0;
    c.step = all[(std::size_t)target];
}

void cursor_tick(double seconds, CursorState* cursor, double* play) {
    CursorState& c = *cursor;
    if (!c.playing || c.live || !(seconds > 0)) return;
    // A large whole advance would round away the fraction from the previous tick.
    double whole;
    *play += std::modf(seconds * c.speed, &whole);
    const bool carry = *play >= 1;
    if (carry) *play -= 1;
    // The distance between signed stamps can span the full unsigned range.
    // A tick of 2^64 steps or more reaches the end from any stamp.
    const auto advance = whole < 0x1p64 ? static_cast<std::uint64_t>(whole) + carry : UINT64_MAX;
    if (advance == 0) return;
    const auto remaining = static_cast<std::uint64_t>(c.latest) - static_cast<std::uint64_t>(c.step);
    if (c.step >= c.latest || advance >= remaining) {
        c.live = true;
        c.playing = false;
        *play = 0;
        c.step = c.latest;
        return;
    }
    // If the advance exceeds the signed range, the distance left fits in it.
    if (advance <= INT64_MAX) c.step += static_cast<std::int64_t>(advance);
    else c.step = c.latest - static_cast<std::int64_t>(remaining - advance);
}

CursorState cursor_wanted(CursorState cursor, const nlohmann::json& args) {
    const auto has = [&](const char* key, auto is) { return args.contains(key) && (args[key].*is)(); };
    const bool step = has("step", &nlohmann::json::is_number_integer);
    const bool playing = has("playing", &nlohmann::json::is_boolean);
    if (has("speed", &nlohmann::json::is_number)) cursor.speed = args["speed"].get<double>();
    if (step) cursor.step = args["step"].get<std::int64_t>();
    if (playing) cursor.playing = args["playing"].get<bool>();
    if (step || (playing && cursor.playing)) cursor.live = false;
    if (has("live", &nlohmann::json::is_boolean)) cursor.live = args["live"].get<bool>();
    if (cursor.live) cursor.playing = false;
    return cursor;
}

nlohmann::json cursor_json(const CursorState& c) {
    return {{"step", c.step},       {"first", c.first},     {"latest", c.latest},
            {"live", c.live},       {"playing", c.playing}, {"speed", c.speed}};
}

}  // namespace caliper_builder
