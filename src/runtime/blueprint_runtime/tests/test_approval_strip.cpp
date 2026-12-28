// Approval Strip Layout Tests
#include "runtime/blueprint_runtime/approval_strip.h"
#include "runtime/blueprint_runtime/layout_rect.h"
#include "support/approval_strip_fixture.h"

#include <doctest/doctest.h>

#include <string>

using namespace caliper_host;
using approval_cards_test::check_strip;
using approval_cards_test::measure;
using approval_cards_test::review_shape;

namespace {

ApprovalCardShape loss_shape() {
    ApprovalCardShape s;
    s.who = "Caliper API";
    return s;
}

ApprovalLayoutInput input(float w, float h, int n) {
    ApprovalLayoutInput in;
    in.width = w;
    in.window_h = h;
    in.waiting = n;
    for (int i = 0; i < n; ++i) in.cards.push_back(i % 3 == 2 ? loss_shape() : review_shape());
    return in;
}

}  // namespace

TEST_CASE("approval cards: the strip's layout at two window sizes with one, three and eight cards") {
    const ApprovalLayoutMetrics m = ApprovalLayoutMetrics::for_text_scale(1.0f);
    struct Case {
        float w, h;
        int n, shown;
        float card_w;
    };
    // The label takes 72 px and its margins; a card is at least 340 px wide
    // and at most 620.
    const Case cases[] = {
        {2560, 1440, 1, 1, 620}, {2560, 1440, 3, 3, 620}, {2560, 1440, 8, 7, 0},
        {1440, 900, 1, 1, 620},  {1440, 900, 3, 3, 441},  {1440, 900, 8, 3, 0},
    };
    for (const Case& k : cases) {
        INFO(k.w << "x" << k.h << " with " << k.n);
        const ApprovalLayoutInput in = input(k.w, k.h, k.n);
        const ApprovalStripLayout L = layout_approval_strip(in, m, measure());
        check_strip(L, in, m);
        CHECK((int)L.cards.size() == k.shown);
        CHECK(L.hidden == k.n - k.shown);
        if (k.card_w > 0) CHECK(L.cards[0].card.w == doctest::Approx(k.card_w));
        CHECK(L.cards[0].card.w >= m.min_card);
        // A review of three changed keys with warnings: the header, three
        // lines, the warnings and the buttons.
        CHECK(L.height == 2 * m.pad + m.gap + m.line + 3 * m.line + m.line + m.gap + m.button + m.gap);
        CHECK(L.cards[0].diff_shown == 3);
        CHECK_FALSE(L.cards[0].diff_folded);
        CHECK(!L.cards[0].warnings.empty());
        CHECK(!L.cards[0].diff.empty());
        CHECK(!L.label.empty());
        if (k.n >= 3) {
            // The third card is a destructive one: one line, no Diff button.
            CHECK(L.cards[2].diff.empty());
            CHECK(L.cards[2].body.h == m.line);
        }
    }
}

TEST_CASE("approval cards: what collapses as the window shrinks, and the minimums grow with the text scale") {
    const ApprovalLayoutMetrics m = ApprovalLayoutMetrics::for_text_scale(1.0f);
    // A short window: the strip keeps to its share; the compact lines past
    // the first fold into "+N", then the warnings row goes.
    {
        ApprovalLayoutInput in = input(1440, 300, 1);
        in.cards[0] = review_shape(6, true);
        const ApprovalStripLayout L = layout_approval_strip(in, m, measure());
        check_strip(L, in, m);
        CHECK(L.cards[0].diff_shown == 1);
        CHECK(L.cards[0].diff_folded);
        CHECK(L.cards[0].warnings.empty());
    }
    // More lines than the most: four rows, three lines and "+3".
    {
        ApprovalLayoutInput in = input(1440, 900, 1);
        in.cards[0] = review_shape(6, false);
        const ApprovalStripLayout L = layout_approval_strip(in, m, measure());
        CHECK(L.cards[0].diff_shown == 3);
        CHECK(L.cards[0].diff_folded);
        CHECK(L.cards[0].body.h == 4 * m.line);
    }
    // A narrow window: the label goes, one card shows and the rest fold.
    {
        const ApprovalLayoutInput in = input(300, 900, 3);
        const ApprovalStripLayout L = layout_approval_strip(in, m, measure());
        check_strip(L, in, m);
        CHECK(L.label.empty());
        CHECK(L.cards.size() == 1);
        CHECK(L.hidden == 2);
    }
    // At text scale 2 every minimum doubles: at 1440 one card fits beside the label.
    {
        const ApprovalLayoutMetrics m2 = ApprovalLayoutMetrics::for_text_scale(2.0f);
        CHECK(m2.min_card == 2 * m.min_card);
        CHECK(m2.line == 2 * m.line);
        const ApprovalLayoutInput in = input(1440, 900, 3);
        const ApprovalStripLayout L = layout_approval_strip(in, m2, measure(2.0f));
        check_strip(L, in, m2);
        CHECK(L.cards.size() == 1);
        CHECK(L.hidden == 2);
        CHECK(L.cards[0].card.w >= m2.min_card);
        CHECK(L.height == doctest::Approx(2 * layout_approval_strip(input(1440, 900, 3), m, measure()).height));
    }
    // A decided card: its outcome on one line and no buttons.
    {
        ApprovalLayoutInput in = input(1440, 900, 1);
        in.cards[0].decided = true;
        in.waiting = 0;
        const ApprovalStripLayout L = layout_approval_strip(in, m, measure());
        check_strip(L, in, m);
        CHECK(L.cards[0].approve.empty());
        CHECK(L.cards[0].deny.empty());
        CHECK(L.cards[0].diff.empty());
        CHECK(L.cards[0].body.h == m.line);
        CHECK(L.cards[0].warnings.empty());
        // A refused card: the whole reason under that line.
        in.cards[0].message = "The Python interpreter or the script changed before launch. Review the run again.";
        in.width = m.min_card;
        const ApprovalStripLayout refused = layout_approval_strip(in, m, measure());
        check_strip(refused, in, m);
        CHECK(refused.cards[0].approve.empty());
        CHECK(refused.cards[0].body.h == m.line);
        const auto lines = wrap_card_text(in.cards[0].message, refused.cards[0].warnings.w,
                                          [&](const std::string& text) { return measure()(text, WidgetFont::label); });
        CHECK(lines.size() > 1);
        CHECK(refused.cards[0].warnings.h == doctest::Approx(m.line * (float)lines.size()));
    }
    // No card, no strip.
    ApprovalLayoutInput none;
    none.width = 1440;
    none.window_h = 900;
    CHECK(layout_approval_strip(none, m, measure()).height == 0.0f);
}

TEST_CASE("approval cards: a short strip fits a warning beside interpreter details") {
    const ApprovalLayoutMetrics m = ApprovalLayoutMetrics::for_text_scale(1.0f);
    ApprovalLayoutInput in = input(900.0f, 320.0f, 2);
    in.cards[0] = review_shape(1, true);
    in.cards[0].warning_texts = {"Use a theme color token."};
    in.cards[1] = loss_shape();
    in.cards[1].body_lines = 3;
    in.cards[1].details = true;

    const ApprovalStripLayout lay = layout_approval_strip(in, m, measure());
    check_strip(lay, in, m);
    REQUIRE(lay.cards.size() == 2);
    const ApprovalCardLayout& review = lay.cards[0];
    CHECK(review.diff_shown == 1);
    CHECK(review.warnings.y == review.body.bottom());
    CHECK(review.warnings.h == m.line);
    CHECK(review.warnings.bottom() <= review.approve.y);
    CHECK_FALSE(review.diff.empty());
    const ApprovalCardLayout& run = lay.cards[1];
    CHECK(run.body.h >= 2.0f * m.line);
    CHECK_FALSE(run.diff.empty());
    CHECK(approval_detail_label(in.cards[0].review, in.cards[0].details) == std::string("Diff"));
    CHECK(approval_detail_label(in.cards[1].review, in.cards[1].details) == std::string("Details"));
}
