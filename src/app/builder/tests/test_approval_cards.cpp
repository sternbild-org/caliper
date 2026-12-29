// Compact Diff and Strip Height Tests
#include "app/builder/approval_cards.h"
#include "runtime/blueprint_runtime/approval_strip.h"
#include "runtime/blueprint_runtime/diff_line.h"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace caliper_host;

TEST_CASE("approval cards: the compact lines of a unified diff pair a removed and an added key") {
    const std::string diff = "--- a/x.blueprint.toml\n+++ b/x.blueprint.toml\n@@ -3,2 +3,3 @@\n [panels.options]\n"
                             "-y_log = true\n+y_log = false\n+x_label = \"Step\"\n-title = \"Old\"\n";
    const std::vector<WidgetDiffLine> lines = approval_diff_from_unified(diff);
    REQUIRE(lines.size() == 3);
    CHECK(lines[0].kind == WidgetDiffLine::Kind::changed);
    CHECK(lines[0].key == "y_log");
    CHECK(lines[0].before == "true");
    CHECK(lines[0].after == "false");
    CHECK(lines[1].kind == WidgetDiffLine::Kind::added);
    CHECK(lines[1].key == "x_label");
    CHECK(lines[2].kind == WidgetDiffLine::Kind::removed);
    CHECK(lines[2].before == "\"Old\"");
}

TEST_CASE("approval cards: the compact lines of a diff of two files hold no label and pair inside each file") {
    const std::string diff = "--- a/blueprint.toml\n+++ b/blueprint.toml\n@@ -4 +4 @@\n-version = 1\n+version = 2\n"
                             "--- a/pieces/glow/1/ui.luau\n+++ b/pieces/glow/2/ui.luau\n@@ -1,3 +1,2 @@\n"
                             "--- The old title.\n-local gain = 1\n-}\n+local gain = 2\n+}\n";
    const std::vector<WidgetDiffLine> lines = approval_diff_from_unified(diff);
    REQUIRE(lines.size() == 5);
    CHECK(lines[0].key == "version");
    CHECK(lines[0].after == "2");
    CHECK(lines[1].kind == WidgetDiffLine::Kind::removed);
    CHECK(lines[1].key == "-- The old title.");
    CHECK(lines[2].kind == WidgetDiffLine::Kind::changed);
    CHECK(lines[2].key == "local gain");
    CHECK(lines[2].before == "1");
    CHECK(lines[2].after == "2");
    CHECK(lines[3].kind == WidgetDiffLine::Kind::removed);
    CHECK(lines[4].kind == WidgetDiffLine::Kind::added);
}

// ---- the layout ---------------------------------------------------------------------------

TEST_CASE("approval cards: the strip's height changes while open only after the strips' delays") {
    ApprovalStripHeight h;
    CHECK(h.update(0.0, false, 100) == 0);
    CHECK(h.update(1.0, true, 100) == 100);   // opening takes it at once
    CHECK(h.update(1.1, true, 160) == 100);   // taller: after the open delay
    CHECK(h.update(1.5, true, 160) == 100);
    CHECK(h.update(1.61, true, 160) == 160);
    CHECK(h.update(2.0, true, 100) == 160);   // lower: after the close delay
    CHECK(h.update(3.9, true, 100) == 160);
    CHECK(h.update(4.01, true, 100) == 100);
    CHECK(h.update(4.1, false, 100) == 0);
}
