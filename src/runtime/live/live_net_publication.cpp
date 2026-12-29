// Preserve view identities across reconnects while the frame uses its last list.
#include "runtime/live/live_net_publication.h"

#include "core/runner/probe_history_series.h"
#include "runtime/live/live_net_source_internal.h"

#include <utility>

namespace caliper_live {

namespace wire = caliper_net::wire;
using caliper_net::Json;

NetPublishedView::NetPublishedView(uint64_t key, const wire::ViewInfo& info)
    : key(key), name(info.name), kind((uint32_t)info.kind), view_id(info.id) {}

void NetPublishedView::data_view(Json* resolved, Json* offer) const {
    if (resolved) *resolved = resolved_;
    if (offer) *offer = offer_;
}

uint64_t NetPublishedView::advance() {
    return ++seq_;
}

void NetPublication::Receiver::note_timelines(const wire::Views& v) {
    // The step is the first value of a stamp only when the first timeline
    // is the sequence `step`; the codec refuses other VIEWS, and this
    // reads nothing as the step when a timeline of another kind is first.
    const Json* first = v.timelines.is_array() && !v.timelines.items().empty() ? &v.timelines.items().front() : nullptr;
    const Json* kind = first && first->is_object() ? first->find("kind") : nullptr;
    const Json* name = first && first->is_object() ? first->find("name") : nullptr;
    timelines_listed_ = kind && kind->is_string() && kind->as_string() == CALIPER_NET_TIMELINE_SEQUENCE && name &&
                        name->is_string() && name->as_string() == "step";
}

bool NetPublication::Receiver::session_changed(const std::string& session) const {
    return !views_session_.empty() && !same_session(session);
}

NetPublication::Probes NetPublication::Receiver::probes(const wire::Views& v) const {
    const auto probe_rows = probe_history_offer_rows(v, timelines_listed_);
    std::map<std::string, std::uint64_t> series_ids;
    for (const auto& view : v.list)
        if (view.kind == CALIPER_NET_KIND_SERIES) series_ids.emplace(view.name, view.id);
    auto probe_ids = probe_history_offer_ids(series_ids, probe_rows);
    return {probe_rows, std::move(series_ids), std::move(probe_ids)};
}

bool NetPublication::Receiver::probes_changed(const Probes& probes) const {
    return probes.ids != probe_offer_ids_;
}

bool NetPublication::Receiver::is_probe(const std::string& name) const {
    return probe_offer_ids_.count(name) != 0;
}

void NetPublication::Receiver::set_probes(Ids ids) {
    probe_offer_ids_ = std::move(ids);
}

std::shared_ptr<NetView> NetPublication::Receiver::create(const wire::ViewInfo& info) {
    auto view = std::make_shared<NetView>(next_key_, info);
    ++next_key_;
    return view;
}

NetView* NetPublication::Frame::find(uint64_t key) const {
    for (const auto& v : frame_views_)
        if (v->key == key) return v.get();
    return nullptr;
}

NetView* NetPublication::Frame::find(const std::string& name) const {
    for (const auto& v : frame_views_)
        if (v->name == name) return v.get();
    return nullptr;
}

std::shared_ptr<NetView> NetPublication::match(const Views& old, const wire::ViewInfo& vi) {
    std::shared_ptr<NetView> keep;
    for (const auto& o : old)
        if (o->name == vi.name && o->view_id == vi.id && o->kind == (uint32_t)vi.kind) keep = o;
    return keep;
}

void NetPublication::set_offers(const Views& next, const wire::Views& v) {
    for (const auto& view : next)
        for (size_t i = 0; i < v.list.size() && i < v.views.size(); ++i)
            if (v.list[i].name == view->name) view->set_offer(v.views.at(i));
}

void NetPublication::publish(const Views& next, std::optional<std::size_t> probe_rows, Receiver& receiver,
                             const std::string& session) {
    views_ = next;
    probe_offer_rows_ = probe_rows;
    receiver.set_session(session);
    ++views_gen_;
}

std::shared_ptr<NetView> NetPublication::find(uint64_t key) const {
    for (const auto& v : views_)
        if (v->key == key) return v;
    return nullptr;
}

bool NetPublication::sync(Frame& frame, std::vector<SourceView>* views) const {
    if (views_gen_ == frame.seen_gen_) return false;
    frame.seen_gen_ = views_gen_;
    frame.frame_views_ = views_;
    views->clear();
    for (const auto& v : frame.frame_views_) {
        if (v->kind == CALIPER_LIVE_KIND_SERIES && is_probe_history_series(v->name, probe_offer_rows_))
            continue;
        views->push_back({v->key, v->name, v->kind});
    }
    return true;
}

void NetPublication::set_cadence(const std::string& name, const Json& cadence) {
    cadences_[name] = cadence.dump();
}

void NetPublication::clear_cadences() {
    cadences_.clear();
}

}  // namespace caliper_live
