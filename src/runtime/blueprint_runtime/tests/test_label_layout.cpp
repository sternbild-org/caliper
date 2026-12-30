// The tests of label placement and of the text cut: the limit of labels in a panel and their priority,
// and the longest prefix that fits (design/instrument-interface.md, Label Placement).
#include <doctest/doctest.h>

#include "runtime/scene/label_layout.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

using namespace caliper_host;

namespace {

// A small fixed generator, so that the cases are the same on every machine.
struct Lcg {
    std::uint32_t s;
    float next(float lo, float hi) {
        s = s * 1664525u + 1013904223u;
        return lo + (hi - lo) * (float)(s >> 8) / (float)(1u << 24);
    }
};

}  // namespace

TEST_CASE("a panel places at most 512 labels, the first in priority") {
    const LabelRect panel{0, 0, 100000, 100000};
    std::vector<LabelBox> boxes;
    for (int i = 0; i < 600; ++i) boxes.push_back({(float)(i % 30) * 300 + 50, (float)(i / 30) * 300 + 50, 40, 10, 600 - i});
    const std::vector<PlacedLabel> placed = place_labels(boxes, panel, {});
    int shown = 0;
    for (const PlacedLabel& p : placed) shown += p.shown;
    CHECK(shown == (int)kMaxLabels);
    // The lowest priorities are the last boxes, and those are shown.
    CHECK(placed[599].shown);
    CHECK_FALSE(placed[0].shown);
}

TEST_CASE("a cut text shows each number and each sign whole or not at all") {
    // One unit of width for each character.
    const auto characters = [](std::string_view t) {
        return (float)std::count_if(t.begin(), t.end(), [](char c) { return ((unsigned char)c & 0xC0) != 0x80; });
    };
    const std::string ell = kTextEllipsis;
    const auto fit = [&](std::string_view text, float width) { return fit_with_ellipsis(text, width, characters); };
    for (const char* number : {"21.3%", "(40%)", "32x26x26", "#00/31", "4->9", "-0.5", "\xC2\xB1""0.5", "\xE2\x89\x88""12"}) {
        CAPTURE(number);
        const float width = characters(number);
        CHECK(fit(number, width) == number);
        for (float w = 1; w < width; ++w) CHECK(fit(number, w) == ell);
        // A space before the ellipsis shows that the number is whole.
        const std::string line = std::string(number) + " of the units";
        CHECK(fit(line, width + 1) == ell);
        CHECK(fit(line, width + 2) == number + (" " + ell));
        CHECK(fit(line, width + 3) == number + (" o" + ell));
    }
    CHECK(fit("active 21.3%", 11) == "active" + ell);
    CHECK(fit("active 21.3%", 6) == "activ" + ell);
    CHECK(fit("4 -> 9 (p)", 5) == "4 " + ell);   // not "4 -", which is another sign
    CHECK(fit("4 -> 9 (p)", 6) == "4 -> " + ell);
    // A name with a digit in it is a word.
    CHECK(fit("mnist-10", 7) == "mnist-" + ell);
    CHECK(fit("conv1", 4) == "con" + ell);
    CHECK(fit("\xCE\xB1lpha", 4) == "\xCE\xB1lp" + ell);
}

TEST_CASE("a cut text of 1,024 bytes takes few measures and gives what a search from the end gives") {
    std::string text;
    Lcg g{7};
    for (int i = 0; i < 1024; ++i) text.push_back(g.next(0, 1) < 0.15f ? ' ' : (char)('a' + (int)g.next(0, 26)));
    int measures = 0;
    // A proportional font: a space is narrow and the letters differ.
    const auto width = [&](std::string_view t) {
        ++measures;
        float w = 0;
        for (char c : t) w += c == ' ' ? 3.0f : 5.0f + (float)(c % 4);
        return w;
    };
    for (float limit : {40.0f, 333.0f, 2000.0f, 5000.0f}) {
        measures = 0;
        const std::string got = fit_with_ellipsis(text, limit, width);
        // The whole text, the ellipsis, and a binary search over fewer places
        // to cut than the text has bytes, which takes at most log2 of that.
        CHECK(measures <= 2 + (int)std::ceil(std::log2((double)text.size())));
        // The longest prefix that fits, found from the end as before.
        std::string want;
        for (std::size_t n = text.size(); n > 0 && want.empty(); --n) {
            if (text[n - 1] == ' ') continue;
            const std::string t = text.substr(0, n) + kTextEllipsis;
            if (width(t) <= limit) want = t;
        }
        if (want.empty()) want = kTextEllipsis;
        CHECK(got == want);
        CHECK(width(got) <= limit);
    }
}
