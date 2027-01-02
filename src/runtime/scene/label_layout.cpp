// The placement of labels (label_layout.h, design/instrument-interface.md,
// Label Placement).
//
// The labels go in order of priority, and among equal priorities in the
// order of the input, so that the same input always gives the same result.
// The markers and every label placed so far are obstacles. A pinned label
// sits with its top-left corner at its anchor whatever it covers, and is an
// obstacle for the labels after it. A point label tries its last position
// first to keep its side during a pan. The usual order is eight positions
// around the anchor, then the same eight at three times that distance
// with a leader line. The label takes the first position that lies
// inside the panel and overlaps no obstacle. A label that finds none is not
// shown, and its caller shows only the anchor. Labels past kMaxLabels in the
// order are not shown either.
#include "runtime/scene/label_layout.h"

#include <algorithm>
#include <cmath>
#include <numeric>

// The live views' library (libcaliper, and the view layer of the web build)
// holds this file, because the scene overlays place their labels with it; the
// blueprint runtime links that library.
namespace caliper_host {

namespace {

// Two rectangles overlap when their interiors meet; touching edges do not.
bool overlaps(const LabelRect& a, const LabelRect& b) {
    return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1;
}

bool inside(const LabelRect& r, const LabelRect& panel) {
    return r.x0 >= panel.x0 && r.y0 >= panel.y0 && r.x1 <= panel.x1 && r.y1 <= panel.y1;
}

// The near distance between an anchor and its label: half the label's
// height, at least 3 pixels. At three times this distance a label above or
// below its anchor clears the near label of the same anchor.
float near_distance(const LabelBox& b) { return std::max(3.0f, std::ceil(0.5f * b.height)); }

// The top-left corner of candidate `k` (0 to 7) at distance `d`: right
// above, right below, left above, left below, above, below, right, left.
void candidate(const LabelBox& b, int k, float d, float* x, float* y) {
    const float ax = b.anchor_x, ay = b.anchor_y, w = b.width, h = b.height;
    switch (k) {
        case 0: *x = ax + d; *y = ay - d - h; return;
        case 1: *x = ax + d; *y = ay + d; return;
        case 2: *x = ax - d - w; *y = ay - d - h; return;
        case 3: *x = ax - d - w; *y = ay + d; return;
        case 4: *x = ax - std::round(0.5f * w); *y = ay - d - h; return;
        case 5: *x = ax - std::round(0.5f * w); *y = ay + d; return;
        case 6: *x = ax + d; *y = ay - std::round(0.5f * h); return;
        default: *x = ax - d - w; *y = ay - std::round(0.5f * h); return;
    }
}

}  // namespace

std::vector<PlacedLabel> place_labels(const std::vector<LabelBox>& boxes, const LabelRect& panel,
                                      const std::vector<LabelRect>& markers) {
    std::vector<PlacedLabel> out(boxes.size());
    std::vector<std::size_t> order(boxes.size());
    std::iota(order.begin(), order.end(), std::size_t(0));
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return boxes[a].priority < boxes[b].priority; });

    std::vector<LabelRect> taken(markers.begin(), markers.end());
    taken.reserve(markers.size() + std::min(boxes.size(), kMaxLabels));
    const auto free_at = [&](const LabelRect& r) {
        if (!inside(r, panel)) return false;
        for (const LabelRect& t : taken)
            if (overlaps(r, t)) return false;
        return true;
    };

    for (std::size_t n = 0; n < order.size(); ++n) {
        const LabelBox& b = boxes[order[n]];
        PlacedLabel& p = out[order[n]];
        p.x = b.anchor_x;
        p.y = b.anchor_y;
        if (n >= kMaxLabels || !std::isfinite(b.anchor_x) || !std::isfinite(b.anchor_y) || !std::isfinite(b.width) ||
            !std::isfinite(b.height) || b.width < 0 || b.height < 0)
            continue;
        if (b.pinned) {
            p.shown = true;
            taken.push_back({b.anchor_x, b.anchor_y, b.anchor_x + b.width, b.anchor_y + b.height});
            continue;
        }
        const float d = near_distance(b);
        // Each ring has the eight directions of candidate(). Try each position at most once.
        constexpr int directions = 8, positions = 2 * directions;
        const auto try_at = [&](int position) {
            const bool leader = position >= directions;
            float x, y;
            candidate(b, position % directions, leader ? 3.0f * d : d, &x, &y);
            const LabelRect r{x, y, x + b.width, y + b.height};
            if (!free_at(r)) return;
            p = {x, y, true, leader, position};
            taken.push_back(r);
        };
        if (b.preferred >= 0 && b.preferred < positions) try_at(b.preferred);
        for (int i = 0; i < positions && !p.shown; ++i)
            if (i != b.preferred) try_at(i);
    }
    return out;
}

std::vector<LabelRect> pinned_label_slots(const std::vector<LabelBox>& boxes, const LabelRect& panel) {
    std::vector<LabelRect> slots(boxes.size(), panel);
    std::vector<std::size_t> order(boxes.size());
    std::iota(order.begin(), order.end(), std::size_t(0));
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return boxes[a].priority < boxes[b].priority; });

    // Equal horizontal anchors share one slot on each row. Keep the first
    // label in priority order, and let only retained labels divide rows.
    std::vector<std::size_t> retained;
    for (const std::size_t i : order) {
        const auto& a = boxes[i];
        if (!a.pinned) continue;
        const bool coincident = std::any_of(retained.begin(), retained.end(), [&](std::size_t j) {
            const auto& b = boxes[j];
            return a.anchor_x == b.anchor_x && std::fabs(a.anchor_y - b.anchor_y) < 0.5f * (a.height + b.height);
        });
        if (coincident) {
            slots[i].x0 = slots[i].x1 = std::clamp(a.anchor_x, panel.x0, panel.x1);
        } else {
            retained.push_back(i);
        }
    }
    for (const std::size_t i : retained) {
        const auto& a = boxes[i];
        auto& slot = slots[i];
        for (const std::size_t j : retained) {
            const auto& b = boxes[j];
            if (i == j || std::fabs(a.anchor_y - b.anchor_y) >= 0.5f * (a.height + b.height)) continue;
            const float mid = 0.5f * (a.anchor_x + b.anchor_x);
            if (b.anchor_x <= a.anchor_x) slot.x0 = std::max(slot.x0, mid);
            if (b.anchor_x >= a.anchor_x) slot.x1 = std::min(slot.x1, mid);
        }
    }
    return slots;
}

namespace {

// True when the first letter or digit of `part` is a letter.
bool is_word(std::string_view part) {
    for (std::size_t i = 0; i < part.size(); ++i) {
        const auto c = static_cast<unsigned char>(part[i]);
        if (c >= '0' && c <= '9') return false;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return true;
        if (c < 0xC0) continue;   // an ASCII sign, or the rest of a character
        const auto next = i + 1 < part.size() ? static_cast<unsigned char>(part[i + 1]) : 0;
        // The signs outside ASCII: U+0080 to U+00BF, the two signs U+00D7 and U+00F7 for "times" and "divided by",
        // and U+2000 to U+2BFF with the punctuation, the arrows and the mathematical signs.
        if (c == 0xC2 || (c == 0xC3 && (next == 0x97 || next == 0xB7)) || (c == 0xE2 && next < 0xB0)) continue;
        return true;
    }
    return false;
}

}  // namespace

std::string fit_with_ellipsis(std::string_view text, float width,
                              const std::function<float(std::string_view)>& width_of) {
    if (!width_of || !(width >= 0.0f)) return {};
    if (width_of(text) <= width) return std::string(text);
    const std::string_view ell(kTextEllipsis);
    if (width_of(ell) > width) return {};
    // The places where a prefix may end: in and after a word before each
    // character that starts a UTF-8 sequence, and after each other part.
    struct End { std::size_t at; bool word; };
    std::vector<End> ends;
    for (std::size_t from = 0; from < text.size();) {
        if (text[from] == ' ') { ++from; continue; }
        const std::size_t to = std::min(text.find(' ', from), text.size());
        const bool word = is_word(text.substr(from, to - from));
        for (std::size_t i = word ? from + 1 : to; i <= to && i < text.size(); ++i)
            if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) ends.push_back({i, word});
        from = to;
    }
    // Prefix widths grow with their length, thus a binary search finds the
    // longest prefix that fits with its ellipsis.
    std::string best;
    std::string probe;
    std::size_t lo = 0, hi = ends.size();
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        probe.assign(text.substr(0, ends[mid].at));
        if (!ends[mid].word) probe.push_back(' ');
        probe.append(ell);
        if (width_of(probe) <= width) {
            best = probe;
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return best.empty() ? std::string(ell) : best;
}

}  // namespace caliper_host
