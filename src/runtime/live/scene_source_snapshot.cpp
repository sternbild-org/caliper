// Resolve a viewport against the frame feeds or a retained snapshot.
#include "runtime/live/scene_source_snapshot.h"

#include "runtime/draw/draw_host.h"

#include <utility>

namespace caliper_live_views {

void SceneSourceSnapshot::begin_frame() {
    frame_sources.clear();
    frame_feeds.clear();
    frame_panels.clear();
    retained_sources.reset();
    borrowed_entities = false;
}

void SceneSourceSnapshot::add_borrowed(const std::vector<caliper::BoundSource>& sources) {
    borrowed_entities |= !sources.empty();
    frame_sources.insert(frame_sources.end(), sources.begin(), sources.end());
}

caliper_draw::DrawFeed* SceneSourceSnapshot::resolve_feed(
    caliper_draw::DrawFeed* base_feed, bool piece, const std::string& panel,
    const std::string& viewport_panel) {
    if (base_feed && retained_sources) {
        if (piece && !panel.empty() && !retained_sources->panels.count(panel)) {
            // A script can name another panel for the first time in begin_viewport.
            auto sources = std::make_shared<Sources>(*retained_sources);
            sources->panels.insert(panel);
            if (auto feed = base_feed->snapshot()) {
                const auto states = feed->sources();
                sources->states.insert(sources->states.end(), states.begin(), states.end());
                sources->feeds.emplace(base_feed, std::move(feed));
            }
            retained_sources = std::move(sources);
        }
        const auto found = retained_sources->feeds.find(base_feed);
        base_feed = found != retained_sources->feeds.end() ? found->second.get() : nullptr;
    }
    if (base_feed) {
        frame_panels.insert(panel.empty() ? viewport_panel : panel);
        frame_feeds.insert(base_feed);
        const auto sources = base_feed->sources();
        frame_sources.insert(frame_sources.end(), sources.begin(), sources.end());
    }
    return base_feed;
}

std::vector<caliper::BoundSource> SceneSourceSnapshot::frame_states(bool piece) const {
    if (piece && retained_sources) {
        auto states = retained_sources->states;
        states.insert(states.end(), frame_sources.begin(), frame_sources.end());
        return states;
    }
    return retained_sources ? retained_sources->states : frame_sources;
}

std::vector<caliper::BoundSource> SceneSourceSnapshot::current_sources(
    std::shared_ptr<const SourceSnapshot> snapshot, const Resolver& resolve) const {
    std::vector<caliper::BoundSource> out;
    const auto retained = std::dynamic_pointer_cast<const Sources>(std::move(snapshot));
    if (!retained) return out;
    for (const auto& panel : retained->panels) {
        auto* feed = resolve ? resolve(panel) : nullptr;
        if (!feed) continue;
        const auto current = feed->sources();
        out.insert(out.end(), current.begin(), current.end());
    }
    return out;
}

std::shared_ptr<const SceneSourceSnapshot::SourceSnapshot> SceneSourceSnapshot::snapshot_sources(
    std::string_view panel, const Resolver& resolve) const {
    if (borrowed_entities) return {};
    if (retained_sources) return retained_sources;
    auto out = std::make_shared<Sources>();
    out->states = frame_sources;
    out->panels = frame_panels;
    out->panels.insert(std::string(panel));
    auto feeds = frame_feeds;
    if (auto* feed = resolve ? resolve(std::string(panel)) : nullptr)
        feeds.insert(feed);
    for (auto* feed : feeds) {
        auto retained = feed->snapshot();
        if (!retained && !feed->sources().empty()) return {};
        if (retained) out->feeds.emplace(feed, std::move(retained));
    }
    return out;
}

void SceneSourceSnapshot::use_source_snapshot(std::shared_ptr<const SourceSnapshot> snapshot) {
    retained_sources = std::dynamic_pointer_cast<const Sources>(std::move(snapshot));
}

}  // namespace caliper_live_views
