// The layout cases use fixed glyph widths to check the card rectangles.
#pragma once

#include "runtime/blueprint_runtime/approval_strip.h"
#include "runtime/blueprint_runtime/layout_rect.h"

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace approval_cards_test {

using caliper_host::ApprovalCardLayout;
using caliper_host::ApprovalCardShape;
using caliper_host::ApprovalLayoutInput;
using caliper_host::ApprovalLayoutMetrics;
using caliper_host::ApprovalStripLayout;
using caliper_host::WidgetFont;
using caliper_host::WidgetMeasure;
using caliper_host::WidgetRect;
using std::size_t;

// Fixed advances: 7 px a character in the UI face and in mono, 8 in tags.
inline WidgetMeasure measure(float scale = 1.0f) {
    return [scale](const std::string& s, WidgetFont f) {
        size_t n = 0;
        for (unsigned char c : s) n += (c & 0xC0) != 0x80;
        return (float)n * (f == WidgetFont::tag ? 8.0f : 7.0f) * scale;
    };
}

inline ApprovalCardShape review_shape(int lines = 3, bool warnings = true) {
    ApprovalCardShape s;
    s.who = "Caliper MCP";
    s.review = true;
    s.diff_lines = lines;
    s.warnings = warnings;
    return s;
}

inline void check_strip(const ApprovalStripLayout& L, const ApprovalLayoutInput& in, const ApprovalLayoutMetrics& m) {
    const WidgetRect strip{0, 0, in.width, L.height};
    CHECK(L.height > 0.0f);
    CHECK(L.height <= std::floor(in.window_h * m.max_share));
    CHECK(L.cards.size() + (size_t)L.hidden == in.cards.size());
    CHECK(!L.cards.empty());
    CHECK((L.hidden == 0) == L.more.empty());
    if (!L.more.empty()) {
        CHECK(strip.contains(L.more));
        CHECK(L.more.x >= L.cards.back().card.right());
    }
    if (!L.label.empty()) {
        CHECK(strip.contains(L.label));
        CHECK(L.label.right() <= L.cards.front().card.x);
    }
    // The count stands under the label, when several wait.
    if (!L.label.empty()) {
        CHECK((in.waiting > 1) == !L.count.empty());
    } else {
        CHECK(L.count.empty());
    }
    for (size_t i = 0; i < L.cards.size(); ++i) {
        const ApprovalCardLayout& c = L.cards[i];
        INFO("card " << i << " at " << c.card.x << "," << c.card.y << " " << c.card.w << "x" << c.card.h);
        CHECK(strip.contains(c.card));
        CHECK(c.card.w <= m.max_card);
        if (i + 1 < L.cards.size()) {
            CHECK_FALSE(c.card.overlaps(L.cards[i + 1].card));
            CHECK(L.cards[i + 1].card.x > c.card.x);
        }
        std::vector<WidgetRect> parts = {c.who, c.what, c.body, c.warnings, c.approve, c.deny, c.diff};
        for (const WidgetRect& p : parts) {
            if (p.empty()) continue;
            INFO("part at " << p.x << "," << p.y << " " << p.w << "x" << p.h);
            CHECK(c.card.contains(p));
        }
        std::vector<WidgetRect> row = {c.who, c.what};
        std::vector<WidgetRect> buttons = {c.approve, c.deny, c.diff};
        for (auto* group : {&row, &buttons})
            for (size_t a = 0; a < group->size(); ++a)
                for (size_t b = a + 1; b < group->size(); ++b) CHECK_FALSE((*group)[a].overlaps((*group)[b]));
        CHECK(c.body.y >= c.what.bottom());
        if (!c.warnings.empty()) CHECK(c.warnings.y >= c.body.bottom());
        if (!c.approve.empty()) CHECK(c.approve.y >= c.body.bottom());
    }
}

}  // namespace approval_cards_test
