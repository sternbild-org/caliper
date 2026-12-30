// The layout of a blueprint's panels as plain rectangles (blueprint_layout.h), checked
// without a window: the fixtures at two window sizes, tabs, the splits with
// their dividers and the row of controls.
#include "runtime/blueprint_runtime/blueprint_layout.h"

#include <core/commands/command_table.h>
#include <core/session/blueprint_edit.h>
#include <core/blueprint/format.h>

#include <doctest/doctest.h>

#include <cmath>
#include <fstream>
#include <sstream>

using namespace caliper_host;
namespace blueprint = caliper_builder::blueprint;

namespace {

blueprint::Blueprint fixture(const std::string& name) {
    std::ifstream in(std::string(CALIPER_BLUEPRINT_FIXTURES) + "/" + name, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    auto parsed = blueprint::parse_toml(ss.str());
    REQUIRE_MESSAGE(parsed.ok(), name);
    return parsed.blueprint;
}

BlueprintLayout lay(const blueprint::Blueprint& s, float w, float h, float scale = 1.0f, const BlueprintTabChoice& tabs = {}) {
    const auto root = caliper_builder::effective_layout(s);
    REQUIRE(root);
    return compute_blueprint_layout(*root, s, {0, 0, w, h}, BlueprintLayoutMetrics::for_text_scale(scale), tabs);
}

bool same(const BlueprintRect& r, float x, float y, float w, float h) {
    return r.x == x && r.y == y && r.w == w && r.h == h;
}

// Every panel inside the area, on whole pixels, and no two overlapping.
void check_tiling(const BlueprintLayout& l, float w, float h) {
    for (const auto& p : l.panels) {
        CAPTURE(p.id);
        CHECK(p.rect.x >= 0);
        CHECK(p.rect.y >= 0);
        CHECK(p.rect.right() <= w);
        CHECK(p.rect.bottom() <= h);
        CHECK(p.rect.x == std::round(p.rect.x));
        CHECK(p.rect.w == std::round(p.rect.w));
        CHECK(p.rect.h == std::round(p.rect.h));
    }
    for (size_t i = 0; i < l.panels.size(); ++i)
        for (size_t j = i + 1; j < l.panels.size(); ++j) {
            const BlueprintRect& a = l.panels[i].rect;
            const BlueprintRect& b = l.panels[j].rect;
            const bool apart = a.right() <= b.x || b.right() <= a.x || a.bottom() <= b.y || b.bottom() <= a.y;
            CHECK_MESSAGE(apart, l.panels[i].id << " overlaps " << l.panels[j].id);
        }
}

}  // namespace

TEST_CASE("layout: the dashboard at 2560x1440 and 1440x900") {
    const blueprint::Blueprint s = fixture("dashboard.blueprint.toml");
    {
        const BlueprintLayout l = lay(s, 2560, 1440);
        REQUIRE(l.panels.size() == 3);
        CHECK(l.tabs.empty());
        // A vertical split of 0.65 over 1439 px (one is the rule), then a
        // horizontal split in halves over 2559 px.
        CHECK(same(l.find("curves")->rect, 0, 0, 1280, 935));
        CHECK(same(l.find("attention")->rect, 1281, 0, 1279, 935));
        CHECK(same(l.find("rows")->rect, 0, 936, 2560, 504));
        CHECK(l.find("curves")->path == "0.0");
        CHECK(l.find("rows")->path == "1");
        check_tiling(l, 2560, 1440);
    }
    {
        const BlueprintLayout l = lay(s, 1440, 900);
        CHECK(same(l.find("curves")->rect, 0, 0, 720, 584));
        CHECK(same(l.find("attention")->rect, 721, 0, 719, 584));
        CHECK(same(l.find("rows")->rect, 0, 585, 1440, 315));
        check_tiling(l, 1440, 900);
    }
    // An area that does not start at the origin moves every rectangle with it.
    {
        const auto root = caliper_builder::effective_layout(s);
        const BlueprintLayout l = compute_blueprint_layout(*root, s, {10, 50, 1440, 900}, BlueprintLayoutMetrics::for_text_scale(1));
        CHECK(same(l.find("curves")->rect, 10, 50, 720, 584));
        CHECK(same(l.find("rows")->rect, 10, 635, 1440, 315));
    }
}

TEST_CASE("layout: tabs show one child under a strip of labels") {
    const blueprint::Blueprint s = fixture("every-primitive.blueprint.toml");
    const float tab = BlueprintLayoutMetrics::for_text_scale(1.0f).tab_bar_h;
    {
        const BlueprintLayout l = lay(s, 1440, 900);
        REQUIRE(l.tabs.size() == 1);
        CHECK(l.tabs[0].path == "");
        CHECK(l.tabs[0].active == 0);
        CHECK(l.tabs[0].labels == std::vector<std::string>{"Tensors", "Tables", "Text"});
        CHECK(same(l.tabs[0].bar, 0, 0, 1440, tab));
        // The first tab: a horizontal split of three equal shares.
        REQUIRE(l.panels.size() == 3);
        CHECK(same(l.find("s")->rect, 0, tab, 479, 900 - tab));
        CHECK(same(l.find("h")->rect, 480, tab, 480, 900 - tab));
        CHECK(same(l.find("p3")->rect, 961, tab, 479, 900 - tab));
        CHECK(l.find("img") == nullptr);
        CHECK_FALSE(l.find("s")->tab);
        check_tiling(l, 1440, 900);
    }
    {
        // The second tab holds a nested tabs node; its first tab shows.
        const BlueprintLayout l = lay(s, 2560, 1440, 1.0f, {{"", 1}});
        REQUIRE(l.tabs.size() == 2);
        CHECK(l.tabs[1].path == "1.1");
        CHECK(l.tabs[1].labels == std::vector<std::string>{"sample_png", "run42_metrics", "gpu"});
        REQUIRE(l.panels.size() == 2);
        const BlueprintLayoutPanel* p2 = l.find("p2");
        const BlueprintLayoutPanel* img = l.find("img");
        REQUIRE(p2);
        REQUIRE(img);
        CHECK(p2->rect.y == tab);
        CHECK(p2->rect.h == std::round(0.3f * (1440 - tab - 1)));
        CHECK(l.tabs[1].bar.y == p2->rect.bottom() + 1);
        CHECK(img->rect.y == l.tabs[1].bar.bottom());
        CHECK(img->rect.bottom() == 1440);
        CHECK(img->tab);
        CHECK_FALSE(p2->tab);
        check_tiling(l, 2560, 1440);
    }
    {
        const BlueprintLayout l = lay(s, 1440, 900, 1.0f, {{"", 1}, {"1.1", 2}});
        CHECK(l.find("gpu") != nullptr);
        CHECK(l.find("img") == nullptr);
        CHECK(l.tabs[1].active == 2);
    }
    {
        // A choice out of range shows the first tab.
        const BlueprintLayout l = lay(s, 1440, 900, 1.0f, {{"", 9}});
        CHECK(l.tabs[0].active == 0);
        CHECK(l.find("s") != nullptr);
    }
    {
        const BlueprintLayout l = lay(s, 1440, 900, 1.0f, {{"", 2}});
        CHECK(l.find("note") != nullptr);
        CHECK(l.tabs.size() == 2);
        CHECK(l.tabs[1].labels == std::vector<std::string>{"Text", "Last value"});
    }
}

TEST_CASE("layout: a tab of an untitled panel shows the label that the help of panel.create gives") {
    blueprint::Blueprint s = fixture("dashboard.blueprint.toml");
    blueprint::Panel curve = s.panels[0];
    curve.bind.at("y").bindings = {"metrics.loss"};
    s.panels = {std::move(curve), fixture("piece-interface.blueprint.toml").panels[0]};
    for (blueprint::Panel& panel : s.panels) panel.title.reset();
    s.layout.emplace();
    s.layout->kind = blueprint::LayoutNode::Kind::tabs;
    for (const blueprint::Panel& panel : s.panels)
        s.layout->children.push_back(blueprint::LayoutNode::of_panel(panel.id));
    const auto labels = [&] {
        const BlueprintLayout l = lay(s, 1440, 900);
        REQUIRE(l.tabs.size() == 1);
        return l.tabs[0].labels;
    };
    const auto untitled = labels();
    CHECK(untitled == std::vector<std::string>{"loss", "UI"});
    const std::string help =
        caliper_builder::find_command_descriptor("panel.create")->args["properties"]["title"]["description"];
    // The help gives both labels as its examples of the text that stands in place of a title.
    CHECK_MESSAGE(help.find("such as " + untitled[0] + " for metrics.loss") != std::string::npos, help);
    CHECK_MESSAGE(help.find("such as " + untitled[1] + ".") != std::string::npos, help);
    CHECK_MESSAGE(help.find("the id when absent") == std::string::npos, help);

    for (blueprint::Panel& panel : s.panels) panel.title = "Named " + panel.id;
    CHECK(labels() == std::vector<std::string>{"Named curves", "Named inspector"});
}

TEST_CASE("layout: the splits and their dividers, for the builder's drags") {
    const blueprint::Blueprint s = fixture("dashboard.blueprint.toml");
    const BlueprintLayout l = lay(s, 2560, 1440);
    REQUIRE(l.splits.size() == 2);
    // The root: a vertical split of 0.65, whose divider is the rule between
    // the upper row and the table.
    const BlueprintLayoutSplit& root = l.splits[0];
    CHECK(root.path == "");
    CHECK_FALSE(root.horizontal);
    CHECK(root.children == 2);
    CHECK(root.ratio == doctest::Approx(0.65));
    CHECK(root.length == 1439.0f);
    CHECK(same(root.rect, 0, 0, 2560, 1440));
    CHECK(same(root.divider, 0, 935, 2560, 1));
    // The upper row: side by side in halves, its divider between the curves
    // and the attention.
    const BlueprintLayoutSplit& row = l.splits[1];
    CHECK(row.path == "0");
    CHECK(row.horizontal);
    CHECK(row.ratio == doctest::Approx(0.5));
    CHECK(same(row.divider, 1280, 0, 1, 935));
    CHECK(row.divider.x == l.find("curves")->rect.right());
    CHECK(row.divider.right() == l.find("attention")->rect.x);
}

// ---- blueprint version 1: control leaves -------------------------------------------

namespace {

blueprint::Blueprint instruments() {
    blueprint::Blueprint s = fixture("instruments.blueprint.toml");
    REQUIRE(s.controls.size() == 2);
    return s;
}

}  // namespace

TEST_CASE("layout: a row of controls takes one control row under the panels") {
    const blueprint::Blueprint s = instruments();
    BlueprintLayoutMetrics m = BlueprintLayoutMetrics::for_text_scale(1.0f);
    const BlueprintLayout l = lay(s, 1200, 800);
    REQUIRE(l.panels.size() == 3);
    const BlueprintLayoutPanel* world = l.find("world");
    const BlueprintLayoutPanel* lr = l.find("lr");
    const BlueprintLayoutPanel* pause = l.find("pause");
    REQUIRE(world);
    REQUIRE(lr);
    REQUIRE(pause);
    CHECK_FALSE(world->control);
    CHECK(lr->control);
    CHECK(pause->control);
    CHECK(lr->rect.h == m.control_row_h);
    CHECK(pause->rect.h == m.control_row_h);
    CHECK(lr->rect.y == pause->rect.y);
    CHECK(lr->rect.w + pause->rect.w + m.gap == 1200);
    // The scene panel takes the rest of the height.
    CHECK(world->rect.h + m.gap + lr->rect.h == 800);
    CHECK(lr->rect.bottom() == 800);
    check_tiling(l, 1200, 800);

    // A control height of the runtime's own replaces the default row.
    m.control_height = [](const blueprint::Control& c) { return c.kind == blueprint::ControlKind::slider ? 50.0f : 40.0f; };
    const auto root = caliper_builder::effective_layout(s);
    const BlueprintLayout l2 = compute_blueprint_layout(*root, s, {0, 0, 1200, 800}, m);
    CHECK(l2.find("lr")->rect.h == 50);
    CHECK(l2.find("world")->rect.h == 800 - 50 - m.gap);
    CHECK(blueprint_layout_fixed_height(*root, s, m) == std::nullopt);
    CHECK(blueprint_layout_fixed_height(root->children[1], s, m) == std::optional<float>(50.0f));
}
