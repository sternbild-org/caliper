#pragma once
// The placement of labels (design/instrument-interface.md, Label
// Placement): a pure function over rectangles, without ImGui, so that tests
// check it without a window and the browser can build it.
//
// The panel places up to kMaxLabels labels in priority order. A label tries
// its preferred position first, then the remaining positions in the two
// rings around its anchor. If no position clears the obstacles inside the
// panel, only the anchor shows. Defined in label_layout.cpp.
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_host {

inline constexpr std::size_t kMaxLabels = 512;

struct LabelRect {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

// One label to place: its anchor, its size, its priority (lower first:
// picks and state, then annotations in blueprint order, then item labels nearest
// first), pin and previous position.
struct LabelBox {
    float anchor_x = 0, anchor_y = 0;
    float width = 0, height = 0;
    int priority = 0;
    bool pinned = false;
    int preferred = -1;     // last free position relative to the anchor, or none
};

struct PlacedLabel {
    float x = 0, y = 0;     // the top-left corner of the text
    bool shown = false;     // false: only the anchor shows, and a hover shows the text
    bool leader = false;    // placed at three times the distance, with a leader line
    int position = -1;      // direction and distance, independent of camera motion
};

// One result for each box, in the order of `boxes`.
std::vector<PlacedLabel> place_labels(const std::vector<LabelBox>& boxes, const LabelRect& panel,
                                      const std::vector<LabelRect>& markers);

// Horizontal slots for pinned labels, with unshifted center anchors. Adjacent
// anchors divide a row at their midpoint. Each slot stays inside the panel.
// Coincident anchors on overlapping rows retain the first label in priority
// order, with input order as the tie-break. Suppressed labels get zero width.
std::vector<LabelRect> pinned_label_slots(const std::vector<LabelBox>& boxes, const LabelRect& panel);

// The ellipsis that ends a cut text, U+2026 in UTF-8.
inline constexpr const char* kTextEllipsis = "\xE2\x80\xA6";

// A text cut to fit `width` (design/instrument-interface.md, Label
// Placement): `text` itself when it fits; else its longest prefix that ends
// on a whole UTF-8 character and on no space, followed by kTextEllipsis, that
// fits; else "" when not even the ellipsis fits. Spaces divide a text into
// parts. A part whose first letter or digit is a letter is a word, and only a
// word can lose its end: "21" for "21.3%" states another value, and "-" for
// "->" is another sign. After a number or a sign, a space stands before the
// ellipsis, because "step 4" with the ellipsis at its end reads as "step 40".
// `width_of` measures a text,
// as ImGui's text size does; a longer prefix must never measure narrower.
// The search measures O(log n) prefixes, thus a text of 1,024 bytes costs
// about a dozen measures.
std::string fit_with_ellipsis(std::string_view text, float width,
                              const std::function<float(std::string_view)>& width_of);

}  // namespace caliper_host
