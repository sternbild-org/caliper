// The frame thread collects sources and retains the feeds for a scene snapshot.
// The host supplies panel feeds. A borrowed entity or a feed without a required copy prevents retention.
#pragma once

#include "runtime/interface_engine/ui_imgui.h"

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_draw {
class DrawFeed;
}

namespace caliper_live_views {

class SceneSourceSnapshot {
public:
    using SourceSnapshot = caliper_ui::UiSceneProvider::SourceSnapshot;
    using Resolver = std::function<caliper_draw::DrawFeed*(const std::string&)>;

    void begin_frame();
    void add_borrowed(const std::vector<caliper::BoundSource>& sources);
    caliper_draw::DrawFeed* resolve_feed(
        caliper_draw::DrawFeed* base_feed, bool piece, const std::string& panel,
        const std::string& viewport_panel);

    std::vector<caliper::BoundSource> frame_states(bool piece) const;
    std::vector<caliper::BoundSource> current_sources(
        std::shared_ptr<const SourceSnapshot> snapshot, const Resolver& resolve) const;
    std::shared_ptr<const SourceSnapshot> snapshot_sources(
        std::string_view panel, const Resolver& resolve) const;
    void use_source_snapshot(std::shared_ptr<const SourceSnapshot> snapshot);

private:
    struct Sources final : SourceSnapshot {
        std::vector<caliper::BoundSource> states;
        std::map<caliper_draw::DrawFeed*, std::shared_ptr<caliper_draw::DrawFeed>> feeds;
        std::set<std::string> panels;
    };

    std::vector<caliper::BoundSource> frame_sources;
    std::shared_ptr<const Sources> retained_sources;
    std::set<caliper_draw::DrawFeed*> frame_feeds;
    std::set<std::string> frame_panels;
    bool borrowed_entities = false;
};

}  // namespace caliper_live_views
