// The layout that a blueprint draws (layout.h).
#include <core/blueprint/layout.h>

#include <cstdint>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

namespace caliper_builder {

using blueprint::LayoutNode;

std::optional<LayoutNode> effective_layout(const blueprint::Blueprint& s) {
    if (s.layout) return s.layout;
    // The panels as version 0 places them: one alone, or a vertical split.
    std::optional<LayoutNode> panels;
    if (s.panels.size() == 1) {
        panels = LayoutNode::of_panel(s.panels[0].id);
    } else if (!s.panels.empty()) {
        LayoutNode split;
        split.kind = LayoutNode::Kind::split;
        split.split = blueprint::SplitDirection::vertical;
        for (const auto& p : s.panels) split.children.push_back(LayoutNode::of_panel(p.id));
        panels = std::move(split);
    }
    if (s.controls.empty()) return panels;
    // Version 1: one row of the controls in declaration order, under the panels.
    std::optional<LayoutNode> row;
    if (s.controls.size() == 1) {
        row = LayoutNode::of_panel(s.controls[0].id);
    } else {
        LayoutNode split;
        split.kind = LayoutNode::Kind::split;
        split.split = blueprint::SplitDirection::horizontal;
        for (const auto& c : s.controls) split.children.push_back(LayoutNode::of_panel(c.id));
        row = std::move(split);
    }
    if (!panels) return row;
    LayoutNode root;
    root.kind = LayoutNode::Kind::split;
    root.split = blueprint::SplitDirection::vertical;
    root.children.push_back(std::move(*panels));
    root.children.push_back(std::move(*row));
    return root;
}

namespace blueprint {

std::vector<double> two_way_shares(double first) {
    // The shortest text of a number from 0.05 to 0.95 is "0." and 1 to 17 digits, which the JSON
    // writer gives the same on each machine.
    std::string digits = nlohmann::json(first).dump().substr(2);
    if (digits.size() < 2) digits += '0';
    std::uint64_t scale = 1;
    for (std::size_t i = 0; i < digits.size(); ++i) scale *= 10;
    const std::uint64_t a = std::stoull(digits);
    // a / scale is `first`, so the first share is a with the decimal point after its second digit,
    // and the second share is (scale - a) in the same way.
    auto percent = [&](std::uint64_t v) {
        std::string t = std::to_string(v);
        t.insert(0, digits.size() - t.size(), '0');
        const std::string whole = std::to_string(std::stoull(t.substr(0, 2)));  // JSON allows no leading zero
        return nlohmann::json::parse(whole + "." + (t.size() > 2 ? t.substr(2) : "0")).get<double>();
    };
    return {percent(a), percent(scale - a)};
}

}  // namespace blueprint

}  // namespace caliper_builder
