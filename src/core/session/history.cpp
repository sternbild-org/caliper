// The kept steps of the open blueprint and the time cursor
// (core/session/history.h, design/instrument-interface.md,
// section Time Transport).
//
// Each source that keeps steps has a ring (kept_values.h): by step, the value
// after the source's history point, at most `depth` values, oldest first.
// The budget shares kHistoryBudgetBytes among the rings by bytes: no ring
// keeps more than kHistorySourceBytes, then the largest rings shorten first
// (water filling), and a ring whose value size is not known yet counts as
// empty.
//
// Each published resource of a program has a ring of versions by step
// (design/programmable-graphics.md, Kept Versions), thinned evenly: when it
// is full, every second version goes and the stride between kept versions
// doubles. The rings of resources share kHistoryResourceBytes, and the
// sources' water filling gets the budget less what the resources hold.
#include <core/session/history.h>
#include <core/session/evaluation_scope.h>

#include <core/source_gate.h>
#include <core/loaders/tensor_ops.h>
#include <core/session/chain_hooks.h>
#include <core/session/resolve.h>
#include <core/session/values.h>
#include <core/blueprint/format.h>

#include "protocol/base/machine_budget.h"
#include "core/session/retained_evaluation.h"
#include "../../../sdk/c/include/caliper/live_net.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <tuple>

namespace caliper_builder {

namespace {

using json = nlohmann::json;

// The largest stride between kept versions of a resource, in steps: the
// steps of the wire, 2^53 - 1, so that doubling never overflows.
constexpr std::int64_t kStrideMax = (std::int64_t(1) << 53) - 1;

bool is_live_catalog(const std::optional<std::string>& catalog) {
    return catalog && catalog->rfind("live:", 0) == 0;
}

// The sources from the root down to `source`, through `from`; empty when the
// chain has a missing source or a cycle.
std::vector<const blueprint::Source*> chain_path(const blueprint::Blueprint& s, const blueprint::Source& source) {
    std::vector<const blueprint::Source*> path;
    std::set<std::string> seen;
    const blueprint::Source* at = &source;
    while (at) {
        if (!seen.insert(at->id).second) return {};
        path.push_back(at);
        if (!at->from) break;
        const blueprint::Source* next = nullptr;
        for (const blueprint::Source& c : s.sources)
            if (c.id == *at->from) next = &c;
        if (!next) return {};
        at = next;
    }
    std::reverse(path.begin(), path.end());
    return path;
}

bool is_shipped(blueprint::TransformOp op) {
    return op == blueprint::TransformOp::slice || op == blueprint::TransformOp::reduce || op == blueprint::TransformOp::normalise;
}

// What one source keeps, from the blueprint.
struct RingPlan {
    std::string catalog;          // the root's catalog id
    std::string evaluation_role;
    std::int64_t requested = 0;   // the depth before the budget
    std::size_t point = 0;        // the chain steps applied to the kept value
    json prefix = json::array();  // their records, which name the chain for a reset
    bool declared = false;        // the source states `history`, so it keeps the steps of a series too

    bool operator==(const RingPlan& other) const {
        return catalog == other.catalog && evaluation_role == other.evaluation_role && requested == other.requested &&
               point == other.point && prefix == other.prefix && declared == other.declared;
    }
};

// The records of the first `point` steps of a chain, which a kept value has
// applied.
json kept_prefix(const std::vector<const blueprint::Source*>& path, std::size_t point) {
    json prefix = json::array();
    std::size_t k = 0;
    for (const blueprint::Source* p : path) {
        json records = blueprint::to_json(*p).value("transform", json::array());
        for (auto& r : records) {
            if (k++ >= point) break;
            if (r.is_object()) r.erase("x");
            prefix.push_back(std::move(r));
        }
    }
    return prefix;
}

// The parsed steps of a prefix, up to the first record that does not parse.
std::vector<TensorTransform> prefix_steps(const json& prefix) {
    std::vector<TensorTransform> steps;
    for (const json& record : prefix) {
        TensorTransform t;
        if (transform_from_json(record, &t)) break;
        steps.push_back(t);
    }
    return steps;
}

std::optional<RingPlan> plan_of(const blueprint::Blueprint& s, const blueprint::Source& source) {
    const std::vector<const blueprint::Source*> path = chain_path(s, source);
    if (path.empty() || !is_live_catalog(path.front()->catalog)) return std::nullopt;
    RingPlan plan;
    const auto& root = *path.front();
    plan.catalog = s.read_catalog(root);
    plan.evaluation_role = root.evaluation_role;
    plan.point = history_point(s, source);
    plan.requested = history_depth(s, source);
    plan.declared = source.history.has_value();
    if (plan.requested <= 0) return std::nullopt;
    plan.prefix = kept_prefix(path, plan.point);
    return plan;
}

struct CursorSource {
    std::string id;
    std::string raw_fallback;
    std::int64_t start = std::numeric_limits<std::int64_t>::min();
    std::int64_t stop = std::numeric_limits<std::int64_t>::max();
};

struct CursorScope {
    std::vector<CursorSource> required;
    std::vector<std::pair<blueprint::Reference, std::uint64_t>> references;
};

bool reads_cursor(const blueprint::Reference& ref) {
    return ref.kind == blueprint::Reference::Kind::state && ref.target == blueprint::kCursorState;
}

void observe_reference(const blueprint::Reference& ref, const ChainContext& ctx, CursorScope& scope) {
    if (ctx.values && !reads_cursor(ref)) scope.references.emplace_back(ref, ctx.values->version(ref));
}

// The same history a held panel binding reads. A window uses its named ring.
// A direct binding can use the attached view if its named ring has no sample.
std::optional<CursorSource> cursor_source(const blueprint::Blueprint& blueprint, const blueprint::Source& source,
                                          const ChainContext& ctx, CursorScope& scope) {
    const auto path = chain_path(blueprint, source);
    if (path.empty() || !is_live_catalog(path.front()->catalog) ||
        caliper::is_on_demand_catalog(*path.front()->catalog)) return std::nullopt;
    for (auto part = path.rbegin(); part != path.rend(); ++part) {
        for (auto step = (*part)->transforms.rbegin(); step != (*part)->transforms.rend(); ++step) {
            if (step->op != blueprint::TransformOp::window) continue;
            if (!(*part)->from) return std::nullopt;
            // A cursor-dependent window can have different bounds at each
            // target, so it cannot set a fixed floor for the other bindings.
            if (std::any_of(step->references.begin(), step->references.end(),
                            [](const auto& item) { return reads_cursor(item.second); })) return std::nullopt;
            CursorSource out{*(*part)->from, {}};
            for (const auto& [_, ref] : step->references) observe_reference(ref, ctx, scope);
            blueprint::Transform literal;
            if (substitute_references(*step, ctx, &literal)) {
                out.start = 1;
                out.stop = 0;
                return out;
            }
            if (literal.start) out.start = *literal.start;
            if (literal.stop) out.stop = *literal.stop;
            return out;
        }
    }
    for (auto part = path.rbegin(); part != path.rend(); ++part)
        if (history_depth(blueprint, **part) > 0) return CursorSource{(*part)->id, *path.front()->catalog};
    return std::nullopt;
}

CursorScope cursor_sources(const blueprint::Blueprint& blueprint, const ValueStore* values) {
    const ChainContext ctx{values};
    CursorScope out;
    for (const blueprint::Panel& panel : blueprint.panels) {
        if (panel.primitive != blueprint::Primitive::ui) continue;
        const std::size_t before = out.required.size();
        bool window_required = false;
        const auto bind = [&](const std::string& binding) {
            const auto* source = blueprint.find_source(binding.substr(0, binding.find('.')));
            if (!source) return;
            auto plan = cursor_source(blueprint, *source, ctx, out);
            if (!plan) return;
            window_required |= plan->raw_fallback.empty();
            out.required.push_back(std::move(*plan));
        };
        for (const auto& [_, slot] : panel.bind) {
            for (const auto& binding : slot.bindings) bind(binding);
            if (slot.bindings.empty() && slot.reference) {
                observe_reference(*slot.reference, ctx, out);
                std::string binding;
                if (!reference_binding(*slot.reference, &ctx, &binding)) bind(binding);
            }
        }
        // A fixed window gates its pane. Other panes allow partial history.
        if (!window_required) out.required.resize(before);
    }
    return out;
}

// Water filling over bytes: the depth of each ring so that all fit the
// budget, the largest rings shortened first.
std::vector<std::int64_t> budget_depths(const std::vector<std::int64_t>& requested,
                                        const std::vector<std::uint64_t>& step_bytes, std::uint64_t budget) {
    const std::size_t n = requested.size();
    std::vector<std::int64_t> depth(requested);
    long double total = 0;
    for (std::size_t i = 0; i < n; ++i) total += (long double)requested[i] * step_bytes[i];
    if (total <= budget) return depth;
    // Find the cap C on each ring's bytes with sum(min(want_i, C)) == budget.
    std::vector<long double> want(n);
    for (std::size_t i = 0; i < n; ++i) want[i] = (long double)requested[i] * step_bytes[i];
    std::vector<long double> sorted(want);
    std::sort(sorted.begin(), sorted.end());
    long double left = budget;
    long double cap = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const long double share = left / (long double)(n - i);
        if (sorted[i] <= share) {
            left -= sorted[i];
            continue;
        }
        cap = share;
        break;
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (step_bytes[i] == 0 || want[i] <= cap) continue;
        depth[i] = (std::int64_t)std::floor(cap / (long double)step_bytes[i]);
    }
    return depth;
}

// Why a ring keeps `depth` of its `requested` steps: the source, the size of
// one step, the share of one source and of all, and the step that helps.
std::string budget_note(const std::string& id, std::int64_t depth, std::int64_t requested, std::uint64_t step_bytes,
                        std::uint64_t total_budget) {
    auto mib = [](std::uint64_t b) {
        char text[32];
        std::snprintf(text, sizeof text, "%.1f MiB", double(b) / double(1 << 20));
        return std::string(text);
    };
    return "The source " + id + " keeps " + std::to_string(depth) + " of its " + std::to_string(requested) +
           " steps, because one step holds " + mib(step_bytes) + ", one source keeps at most " +
           mib(kHistorySourceBytes) + " and all sources share " + mib(total_budget) +
           ". A reduce step in the source before its kept value, such as a mean over an axis, keeps more steps.";
}

// The live registry of the catalog ids each history keeps, so that the live
// catalog copies each of their snapshots (kept_catalog_ids()).
struct CatalogIds {
    std::mutex mutex;
    std::vector<std::string> ids;
};

std::mutex& registry_mutex() {
    static std::mutex m;
    return m;
}

std::map<const StepHistory*, std::shared_ptr<CatalogIds>>& registry() {
    static std::map<const StepHistory*, std::shared_ptr<CatalogIds>> r;
    return r;
}

}  // namespace

std::uint64_t history_budget_bytes() {
    return caliper_host::history_budget_bytes();
}

std::uint64_t history_budget_bytes(std::uint64_t ram_bytes) {
    return caliper_host::resolve_ram_budget(caliper_host::kHistoryBudgetRule, ram_bytes);
}

std::int64_t history_depth(const blueprint::Blueprint& s, const blueprint::Source& source) {
    const std::vector<const blueprint::Source*> path = chain_path(s, source);
    if (path.empty() || !is_live_catalog(path.front()->catalog)) return 0;
    // A chain that holds a window reads kept steps itself and keeps none.
    for (const blueprint::Source* p : path)
        for (const blueprint::Transform& t : p->transforms)
            if (t.op == blueprint::TransformOp::window) return 0;
    if (source.history) return std::max<std::int64_t>(0, *source.history);
    if (source.from) return 0;
    // The first step of a live root that is an operator runs in the script and
    // gives geometry, whose steps this work does not keep.
    if (!source.transforms.empty() && !is_shipped(source.transforms.front().op)) return 0;
    // An on-demand evaluation answers the present model, thus its root keeps
    // steps only when it states `history`.
    if (caliper::is_on_demand_catalog(*path.front()->catalog)) return 0;
    return kDefaultLiveDepth;
}

bool keeps_no_history(const blueprint::Blueprint& s, const blueprint::Source& source) {
    const std::vector<const blueprint::Source*> path = chain_path(s, source);
    if (path.empty() || !is_live_catalog(path.front()->catalog)) return false;
    for (const blueprint::Source* p : path) {
        if (history_depth(s, *p) > 0) return false;
        for (const blueprint::Transform& t : p->transforms)
            if (t.op == blueprint::TransformOp::window) return false;
    }
    return true;
}

bool reads_newest_evaluation(const blueprint::Blueprint& s, const blueprint::Source& source) {
    // An evaluation source that keeps no history (rule G1) reads the newest reply of its run.
    return keeps_no_history(s, source) && caliper::is_on_demand_catalog(*chain_path(s, source).front()->catalog);
}

std::optional<std::pair<std::int64_t, TensorData>> kept_value_at(const StepHistorySource& history,
                                                                  const blueprint::Blueprint* blueprint,
                                                                  const std::string& source, std::int64_t step,
                                                                  DataSources* sources) {
    const blueprint::Source* found = blueprint ? blueprint->find_source(source) : nullptr;
    if (!found) return history.at(source, step);
    // Read the live reply even when the raw history exceeds its budget.
    const std::vector<const blueprint::Source*> path = chain_path(*blueprint, *found);
    if (path.empty()) return history.at(source, step);
    const auto& root = *path.front();
    const bool scoped = !root.evaluation_catalog.empty();
    const bool reads_newest = reads_newest_evaluation(*blueprint, *found);
    if (!reads_newest) return history.at(source, step);
    const std::string catalog = blueprint->read_catalog(root);
    std::optional<std::pair<std::int64_t, TensorData>> newest;
    const bool has_live_provider = sources && sources->get(CatalogKind::live);
    if (reads_newest && has_live_provider) {
        ServedData served = sources->read(catalog, {});
        if (!served.error && served.tensor.valid())
            newest = std::make_pair(served.step.value_or(0), std::move(served.tensor));
    } else {
        newest = history.at(catalog, reads_newest ? std::numeric_limits<std::int64_t>::max() : step);
    }
    if (!newest) return std::nullopt;
    if (scoped) {
        auto value = read_evaluation_tensor(newest->second, root.evaluation_role);
        if (!value.tensor.valid()) return std::nullopt;
        newest->first = value.step.value_or(newest->first);
        newest->second = std::move(value.tensor);
    }
    const std::vector<TensorTransform> steps = prefix_steps(kept_prefix(path, history_point(*blueprint, *found)));
    if (!steps.empty()) {
        TensorResult t = apply_transforms(newest->second, steps);
        if (t.error) return std::nullopt;
        newest->second = std::move(t.tensor);
    }
    return newest;
}

std::size_t history_point(const blueprint::Blueprint& s, const blueprint::Source& source) {
    std::size_t point = 0;
    for (const blueprint::Source* p : chain_path(s, source))
        for (const blueprint::Transform& t : p->transforms) {
            if (!is_shipped(t.op) || !t.references.empty()) return point;
            ++point;
        }
    return point;
}

std::map<std::string, std::int64_t> requested_depths(const blueprint::Blueprint& blueprint) {
    std::map<std::string, std::int64_t> out;
    for (const blueprint::Source& source : blueprint.sources)
        if (const std::optional<RingPlan> plan = plan_of(blueprint, source))
            out[plan->catalog] = std::max(out[plan->catalog], plan->requested);
    return out;
}

std::vector<std::string> kept_catalog_ids(const StepHistory& history) {
    std::shared_ptr<CatalogIds> ids;
    {
        std::lock_guard<std::mutex> lock(registry_mutex());
        const auto it = registry().find(&history);
        if (it == registry().end()) return {};
        ids = it->second;
    }
    std::lock_guard<std::mutex> lock(ids->mutex);
    return ids->ids;
}

struct StepHistory::Impl {
    struct Ring {
        bool raw_view = false;
        bool archive = false;   // complete frames retained for late bindings
        bool series = false;
        std::uint32_t kind = 0;
        std::vector<std::string> dims;
        RingPlan plan;
        std::vector<TensorTransform> steps;   // the prefix, parsed
        std::int64_t depth = 0;               // after the budget
        KeptValues<TensorData> values;
        // Only on the owned scores ring. The frames share the list, thus a change makes another list.
        std::shared_ptr<const AcceptedEvaluations> accepted;
        std::uint64_t displaced = 0;          // packed bytes no longer shared with values
        std::uint64_t step_bytes = 0;         // largest value in the mixed-shape ring
        std::string note;                     // why the budget shortened it
        bool sync_failed = false;             // the chain cannot reduce a series value, so sync_series() does not retry
        std::vector<std::int64_t> shape;
        DType dtype = DType::f32;
    };

    // The versions of one published resource.
    struct ResourceRing {
        std::string program;
        std::string pin;                      // the piece hash of the program when the ring began
        std::uint32_t keep = kResourceKeepDefault;
        std::vector<ResourceField> fields;
        std::int64_t stride = 0;              // steps between kept versions; 0 keeps every version
        bool provisional = false;             // the newest version is kept only until a later one comes
        KeptValues<ResourceVersion> versions;
        mutable std::shared_ptr<const std::vector<ResourceVersion>> published;
        const auto& publish() const {
            if (!published) {
                auto list = std::make_shared<std::vector<ResourceVersion>>();
                list->reserve(versions.size());
                for (const auto& [step, version] : versions) list->push_back(version);
                published = std::move(list);
            }
            return published;
        }
        std::size_t committed() const { return versions.size() - (provisional && !versions.empty() ? 1 : 0); }
        KeptResource summary(const std::string& key) const {
            KeptResource kept;
            kept.key = key;
            if (!versions.empty()) {
                kept.first = versions.begin()->first;
                kept.last = versions.rbegin()->first;
            }
            kept.versions = static_cast<std::int64_t>(versions.size());
            kept.keep = keep;
            kept.stride = stride;
            kept.bytes = versions.bytes();
            kept.fields = fields;
            return kept;
        }
    };

    // A ring belongs to a source of one shown instrument, or it holds a raw view of the
    // run, which all instruments share. A catalog ID alone names the raw ring.
    struct RingKey {
        RingKey(std::string catalog) : id(std::move(catalog)) {}
        RingKey(std::string part, std::string source) : part(std::move(part)), id(std::move(source)) {}
        std::string part, id;
        bool operator<(const RingKey& other) const { return std::tie(part, id) < std::tie(other.part, other.id); }
    };

    // What the history keeps for one shown instrument, besides its source rings.
    struct Part {
        std::string key;
        std::string base;               // for a staged edit, the key of its instrument
        std::set<std::string> shared;   // the sources that a staged edit leaves as they are
        blueprint::Blueprint blueprint;
        std::shared_ptr<const ValueStore> values;
        std::map<std::string, std::int64_t> depths;          // by catalog ID (requested_depths())
        std::map<std::string, RingPlan> evaluation_sources;  // by source ID
        CursorScope scope;
        mutable KeptStepList steps;     // what its readers get of the kept steps
    };

    // What the last frame got of the evaluations of a catalog. Only the frames hold the part, thus the tensors
    // that the history drops go with the last frame that has them.
    struct FrameEvaluations {
        std::weak_ptr<const EvaluationHistory> part;
        RingMark values;   // of the ring, when the part was made
    };

    mutable std::mutex mutex;
    mutable std::map<std::string, FrameEvaluations> evaluations;   // by catalog ID
    std::uint64_t budget_bytes = kHistoryBudgetFloorBytes;
    std::uint64_t pending_bytes = 0;   // incomplete frames of the active attachment
    // The owner admits and releases views under its mutex. Only an edit can
    // obtain a mutable reference. A scan of the other rings only reads them.
    template <class T>
    class Shared {
    public:
        Shared() : value_(std::make_shared<T>()) {}
        Shared(T value) : value_(std::make_shared<T>(std::move(value))) {}
        const T& operator*() const { return *value_; }
        const T* get() const { return value_.get(); }
        const T* operator->() const { return get(); }
        T& edit() {
            if (value_.use_count() > 1) value_ = std::make_shared<T>(*value_);
            return *value_;
        }

    private:
        std::shared_ptr<T> value_;
    };

    using Rings = std::map<RingKey, Shared<Ring>>;
    using Resources = std::map<std::string, Shared<ResourceRing>>;
    struct Contents {
        Rings rings;
        Resources resources;
        Shared<std::vector<Part>> parts{std::vector<Part>(1)};
    };
    // Only the receiver or the drain can write. A view and its owner share the contents
    // until the first overlapping write. Both admission and release take the owner's mutex.
    std::shared_ptr<Contents> data = std::make_shared<Contents>();
    std::shared_ptr<Impl> owner;   // only a read view holds its originating history
    std::map<std::string, KeptSteps> lists;
    std::vector<AcceptedEvaluations::Live> selections;
    Part no_part;
    mutable std::uint64_t visits = 0;

    void edit() {
        if (data.use_count() > 1) data = std::make_shared<Contents>(*data);
    }
    std::map<std::string, std::string> pins;  // the shown instruments' instances of pieces: ID in the script to piece hash
    std::map<std::string, std::string> retained_pins;
    // The largest depth that an instrument of the open project requests, by
    // catalog id (retain_depths()); every run shares it.
    std::map<std::string, std::int64_t> project_depths;
    std::uint64_t resource_bytes = 0;
    std::uint64_t resource_serial = 0;        // the serial of the newest version kept
    CursorState cursor;
    std::optional<double> blueprint_speed;         // the transport's speed at the last configure
    double play = 0;                          // the fraction of a step that play has moved
    std::shared_ptr<CatalogIds> ids = std::make_shared<CatalogIds>();

    std::uint64_t epochs = 0;                 // changes of run or attachment
    std::string run;
    // The evaluation rings of instruments that no window shows, by key, the oldest first.
    std::deque<std::pair<std::string, std::map<std::string, Ring>>> saved_instruments;
    std::deque<std::pair<std::string, std::unique_ptr<Impl>>> inactive;

    // The key "<program>/<resource>" of a ring with the program ID of the instrument. Empty when the
    // instrument has another program under that ID.
    static std::optional<std::string> own_key(const Part& part, const std::string& program, const std::string& key) {
        const auto id = part.blueprint.program_of(program);
        if (!id) return std::nullopt;
        return *id + key.substr(program.size());
    }
    const ResourceRing* resource_ring(const Part& part, const std::string& key) const {
        const std::size_t slash = std::min(key.find('/'), key.size());
        const auto it = data->resources.find(part.blueprint.script_id(key.substr(0, slash)) + key.substr(slash));
        return it == data->resources.end() ? nullptr : it->second.get();
    }
    std::optional<ResourceVersion> resource_at(const Part& part, const std::string& key, std::int64_t step) const {
        const ResourceRing* ring = resource_ring(part, key);
        if (!ring) return std::nullopt;
        const auto v = ring->versions.upper_bound(step);
        if (v == ring->versions.begin()) return std::nullopt;
        return std::prev(v)->second;
    }
    std::vector<ResourceVersion> resource_versions(const Part& part, const std::string& key) const {
        std::vector<ResourceVersion> out;
        if (const ResourceRing* ring = resource_ring(part, key))
            for (const auto& [step, version] : ring->versions) out.push_back(version);
        return out;
    }
    std::vector<KeptResource> kept_resources(const Part& part) const {
        std::vector<KeptResource> out;
        for (const auto& [key, ring] : data->resources)
            if (const auto own = own_key(part, ring->program, key)) out.push_back(ring->summary(*own));
        return out;
    }

    const Part& part(const std::string& key) const {
        for (const Part& p : *data->parts)
            if (p.key == key) return p;
        return no_part;
    }

    // The part of a staged edit of the instrument `key`. An instrument ID has no slash.
    static std::string edit_key(const std::string& key) { return key + "/edit"; }
    static bool is_edit(const std::string& key) { return key.find('/') != std::string::npos; }

    // Whether a source ring belongs to a part. A staged edit reads the sources that it does not change
    // from its instrument.
    static bool owns(const Part& p, const RingKey& key) {
        return key.part == p.key || (!p.base.empty() && key.part == p.base && p.shared.count(key.id) != 0);
    }

    // The ring that `source` names for a part: the ring of its own source, else a raw view.
    const Ring* ring_of(const Part& p, const std::string& source) const {
        auto it = data->rings.find({p.shared.count(source) ? p.base : p.key, source});
        if (it == data->rings.end()) it = data->rings.find(source);
        return it == data->rings.end() ? nullptr : it->second.get();
    }

    // Direct source rings are indexes into the archive. Only transformed
    // sources allocate another payload.
    const Ring* archive_of(const Ring& r) const {
        if (r.raw_view || !r.steps.empty()) return nullptr;
        const auto raw = data->rings.find(r.plan.catalog);
        return raw != data->rings.end() && raw->second->archive ? raw->second.get() : nullptr;
    }

    std::uint64_t bytes() const {
        std::uint64_t total = resource_bytes + pending_bytes;
        for (const auto& [_, ring] : data->rings)
            if (!archive_of(*ring)) total += ring->values.bytes() + ring->displaced;
        return total;
    }

    // What the raw ring of `catalog` requests: 1 for an evaluation view, which
    // keeps only its newest reply (append_to), else 64, or more when an instrument
    // of the project or a source ring of a shown instrument asks for more.
    std::int64_t raw_request(const std::string& catalog) const {
        const auto raw = data->rings.find(catalog);
        if (raw != data->rings.end() && raw->second->archive) return blueprint::limits::kHistorySteps;
        const bool evaluation = caliper::is_on_demand_catalog(catalog);
        std::int64_t want = evaluation ? 1 : kDefaultLiveDepth;
        if (is_owned_evaluation_catalog(catalog)) {
            if (const auto it = project_depths.find(catalog); it != project_depths.end())
                want = std::max(want, it->second);
            for (const Part& p : *data->parts)
                if (const auto it = p.depths.find(catalog); it != p.depths.end()) want = std::max(want, it->second);
            return want;
        }
        if (evaluation) return want;
        if (const auto it = project_depths.find(catalog); it != project_depths.end()) want = std::max(want, it->second);
        for (const auto& [id, ring] : data->rings)
            if (!ring->raw_view && ring->plan.catalog == catalog) want = std::max(want, ring->plan.requested);
        return want;
    }

    std::uint64_t saved_instrument_bytes() const {
        std::uint64_t total = 0;
        for (const auto& [_, saved] : saved_instruments)
            for (const auto& [id, ring] : saved) total += ring.values.bytes();
        return total;
    }

    void swap_run(Impl& other) {
        data->rings.swap(other.data->rings);
        data->resources.swap(other.data->resources);
        pins.swap(other.pins);
        saved_instruments.swap(other.saved_instruments);
        std::swap(blueprint_speed, other.blueprint_speed);
        std::swap(resource_bytes, other.resource_bytes);
        std::swap(cursor, other.cursor);
        std::swap(play, other.play);
    }

    void fit_inactive() {
        std::uint64_t total = bytes() + saved_instrument_bytes(), published = resource_bytes;
        for (const auto& [_, saved] : inactive) {
            total += saved->bytes();
            published += saved->resource_bytes;
        }
        while (!saved_instruments.empty() && total > budget_bytes) {
            const auto& oldest = saved_instruments.front().second;
            for (const auto& [id, ring] : oldest) total -= ring.values.bytes();
            saved_instruments.pop_front();
        }
        while (!inactive.empty() && (total > budget_bytes || published > kHistoryResourceBytes || inactive.size() > 16)) {
            total -= inactive.front().second->bytes();
            published -= inactive.front().second->resource_bytes;
            inactive.pop_front();
        }
    }

    void publish_ids() {
        std::set<std::string> set;
        for (const auto& [id, r] : data->rings) set.insert(r->plan.catalog);
        std::lock_guard<std::mutex> lock(ids->mutex);
        ids->ids.assign(set.begin(), set.end());
    }

    void trim(Ring& r) {
        while ((std::int64_t)r.values.size() > r.depth && !r.values.empty()) r.values.erase(r.values.begin());
    }

    static auto first_of(const Ring& ring, std::int64_t depth) {
        if (ring.values.size() <= static_cast<std::size_t>(depth)) return ring.values.begin();
        return std::prev(ring.values.end(), depth);
    }

    std::shared_ptr<const AcceptedEvaluations> accepted_for(const std::string& catalog) const {
        for (const auto& [key, ring] : data->rings)
            if (ring->accepted && (key.id == catalog || ring->accepted->full.catalog == catalog)) return ring->accepted;
        return nullptr;
    }

    bool retains(const AcceptedEvaluations::Lane& lane, std::int64_t step, bool combined = false) const {
        const auto it = data->rings.find(lane.catalog);
        const auto depth = combined ? lane.combined_depth() : lane.depth;
        return depth && it != data->rings.end() && it->second->values.contains(step) &&
               step >= first_of(*it->second, depth)->first;
    }

    template <class Leaves>
    static void drop_pairs(Shared<Ring>& scores, Leaves leaves) {
        const auto& records = scores->accepted->records;
        if (std::none_of(records.begin(), records.end(), leaves)) return;
        auto list = std::make_shared<AcceptedEvaluations>(*scores->accepted);
        list->records.erase(std::remove_if(list->records.begin(), list->records.end(), leaves), list->records.end());
        scores.edit().accepted = std::move(list);
    }

    // Same-step replacement keeps a pair eligible. Losing either step or
    // falling outside either role's depth removes it, also on a closed tab.
    bool prune_pairs() {
        // Count displaced bytes before an edit. A scan of one pair must
        // leave unrelated scores and their parents shared with the reader.
        std::map<Shared<Ring>*, std::uint64_t> displaced;
        bool resized = false;
        for (auto& [key, scores] : data->rings) {
            if (!scores->accepted) continue;
            auto parent = data->rings.find(scores->accepted->full.catalog);
            if (parent == data->rings.end()) {
                drop_pairs(scores, [](const auto&) { return true; });
                continue;
            }
            auto& full = parent->second;
            const auto first_full = first_of(*full, scores->accepted->full.depth);
            const auto first_combined = first_of(*full, scores->accepted->full.combined_depth());
            const auto first_scores = first_of(*scores, scores->accepted->scores.depth);
            drop_pairs(scores, [&](const AcceptedEvaluations::Record& pair) {
                const auto a = full->values.find(pair.full_step);
                const auto first = pair.combined() ? first_combined : first_full;
                if (a == full->values.end() || a->first < first->first) return true;
                if (pair.combined()) return false;
                const auto b = scores->values.find(pair.scores_step);
                return b == scores->values.end() || b->first < first_scores->first;
            });
            // Several scores can share one displaced parent. Charge each
            // allocation once to its own step in the mixed-shape budget.
            std::set<const std::uint8_t*> counted;
            std::map<std::int64_t, std::uint64_t> parents;
            for (const AcceptedEvaluations::Record& pair : scores->accepted->records) {
                const auto a = full->values.find(pair.full_step);
                if (a->second.data() != pair.full.data() && counted.insert(pair.full.data()).second) {
                    displaced[&full] += pair.full.nbytes();
                    parents[a->first] += pair.full.nbytes();
                    const auto bytes = a->second.nbytes() + parents[a->first];
                    if (bytes > full->step_bytes) {
                        full.edit().step_bytes = bytes;
                        resized = true;
                    }
                }
                if (pair.combined()) continue;
                if (const auto b = scores->values.find(pair.scores_step); b->second.data() != pair.scores.data()) {
                    displaced[&scores] += pair.scores.nbytes();
                    const auto bytes = b->second.nbytes() + pair.scores.nbytes();
                    if (bytes > scores->step_bytes) {
                        scores.edit().step_bytes = bytes;
                        resized = true;
                    }
                }
            }
        }
        std::uint64_t before = 0, after = 0;
        for (auto& [id, ring] : data->rings) {
            const auto found = displaced.find(&ring);
            const auto bytes = found == displaced.end() ? 0 : found->second;
            before += ring->displaced;
            after += bytes;
            if (bytes != ring->displaced) ring.edit().displaced = bytes;
        }
        return resized || before != after;
    }

    void update_pairs() {
        if (!prune_pairs()) return;
        apply_budget();
        fit_inactive();
    }

    void apply_budget() {
        std::vector<std::int64_t> requested;
        std::vector<std::uint64_t> step_bytes;
        for (auto& [id, ring] : data->rings) {
            std::uint64_t largest = 0;
            for (const auto& [step, value] : ring->values) largest = std::max(largest, value.nbytes());
            if (ring->step_bytes != largest) ring.edit().step_bytes = largest;
        }
        prune_pairs();
        for (const auto& [id, ring] : data->rings) {
            const Ring& r = *ring;
            // One source keeps at most its share, so that one raw activation
            // never takes the whole budget from the others.
            std::int64_t want = r.plan.requested;
            if (r.step_bytes > 0)
                want = std::min<std::int64_t>(want, std::int64_t(kHistorySourceBytes / r.step_bytes));
            requested.push_back(want);
            step_bytes.push_back(archive_of(r) ? 0 : r.step_bytes);
        }
        const std::uint64_t resource_limit = std::min(kHistoryResourceBytes, budget_bytes);
        const std::uint64_t used_resources = std::min(resource_bytes, resource_limit) + pending_bytes;
        const std::uint64_t budget = budget_bytes > used_resources ? budget_bytes - used_resources : 0;
        const std::vector<std::int64_t> depth = budget_depths(requested, step_bytes, budget);
        std::size_t i = 0;
        for (auto& [id, ring] : data->rings) {
            const auto want = depth[i++];
            if (ring->depth != want) ring.edit().depth = want;
        }
        bool trimmed = false;
        for (auto& [key, ring] : data->rings) {
            const auto* archive = archive_of(*ring);
            if (archive && archive->depth < ring->depth) ring.edit().depth = archive->depth;
            const auto note = ring->depth < ring->plan.requested
                ? budget_note(key.id, ring->depth, ring->plan.requested, ring->step_bytes, budget_bytes) : "";
            if (ring->note != note) ring.edit().note = note;
            if (ring->values.size() > static_cast<std::size_t>(ring->depth)) {
                trim(ring.edit());
                trimmed = true;
            }
        }
        if (trimmed) prune_pairs();
    }

    static std::optional<std::int64_t> first_usable(const Ring* ring, const CursorSource& source) {
        if (!ring) return std::nullopt;
        const auto sample = ring->values.lower_bound(source.start);
        if (sample == ring->values.end() || sample->first > source.stop) return std::nullopt;
        return sample->first;
    }

    void refresh_cursor_scope() {
        if (owner) return;
        for (std::size_t i = 0; i < data->parts->size(); ++i) {
            const auto& p = (*data->parts)[i];
            if (!p.values || std::all_of(p.scope.references.begin(), p.scope.references.end(), [&](const auto& read) {
                    return p.values->version(read.first) == read.second;
                })) continue;
            auto scope = cursor_sources(p.blueprint, p.values.get());
            edit();
            data->parts.edit()[i].scope = std::move(scope);
        }
    }

    // The latest of the first usable stamps. Earlier samples stay readable
    // through the history even when they cannot supply the whole instrument.
    std::optional<std::int64_t> cursor_floor(const Part& p) const {
        std::int64_t first = std::numeric_limits<std::int64_t>::min();
        for (const CursorSource& source : p.scope.required) {
            auto sample = first_usable(ring_of(p, source.id), source);
            if (!source.raw_fallback.empty()) {
                const auto raw = first_usable(ring_of(p, source.raw_fallback), source);
                if (raw && (!sample || *raw < *sample)) sample = raw;
            }
            // A direct binding can fall back to a live value with no stamp.
            if (sample) first = std::max(first, *sample);
            else if (source.raw_fallback.empty()) return std::nullopt;
        }
        return first;
    }

    static bool shows_steps(const Part& p, const RingKey& key, const Ring& ring) {
        if (!ring.raw_view) return owns(p, key);
        return is_owned_evaluation_catalog(key.id) && p.depths.count(key.id) != 0;
    }

    void restore_direct_windows() {
        for (auto& [_, source] : data->rings) {
            const auto* archive = archive_of(*source);
            if (!archive) continue;
            auto& ring = source.edit();
            KeptValues<TensorData> kept;
            kept.set_all({first_of(*archive, ring.depth), archive->values.end()});
            ring.values = std::move(kept);
            if (ring.values.empty()) continue;
            ring.shape = ring.values.rbegin()->second.shape();
            ring.dtype = ring.values.rbegin()->second.dtype();
        }
    }

    static auto first_visible(const Part& p, const RingKey& key, const Ring& ring, std::int64_t floor) {
        const auto first = ring.raw_view ? first_of(ring, p.depths.at(key.id)) : ring.values.begin();
        return first != ring.values.end() && first->first < floor ? ring.values.lower_bound(floor) : first;
    }

    KeptSteps steps_locked(const Part& p) const {
        if (owner) {
            const auto it = lists.find(p.key);
            return it == lists.end() ? KeptSteps() : it->second;
        }
        const auto floor = cursor_floor(p);
        if (!floor) return {};
        return p.steps.read([&](const auto& add) {
            for (const auto& [key, r] : data->rings)
                if (shows_steps(p, key, *r)) add(r->values, first_visible(p, key, *r, *floor));
            for (const auto& [key, r] : data->resources) add(r->versions, r->versions.lower_bound(*floor));
        }, visits);
    }

    void drop_version(ResourceRing& r, KeptValues<ResourceVersion>::const_iterator it) {
        resource_bytes -= it->second.nbytes();
        r.published.reset();
        r.versions.erase(it);
    }

    void drop_ring(Resources::iterator it) {
        resource_bytes -= it->second->versions.bytes();
        data->resources.erase(it);
    }

    // Drops every second kept version, the oldest and the newest kept ones
    // excepted, and doubles the stride; false when fewer than three are kept.
    bool thin(ResourceRing& r) {
        const std::size_t n = r.committed();
        if (n < 3) return false;
        const auto last = r.versions.begin() + (std::ptrdiff_t)(n - 1);
        const std::uint64_t span = static_cast<std::uint64_t>(last->first) - static_cast<std::uint64_t>(r.versions.begin()->first);
        const std::int64_t gap = (std::int64_t)std::max<std::uint64_t>(1, std::min<std::uint64_t>(span / (n - 1), kStrideMax));
        r.published.reset();
        resource_bytes -= r.versions.bytes();
        r.versions.erase_if([&, i = std::size_t(0)](const auto&) mutable {
            const std::size_t at = i++;
            return at % 2 == 1 && at < n - 1;
        });
        resource_bytes += r.versions.bytes();
        r.stride = r.stride == 0 ? 2 * gap : std::min<std::int64_t>(2 * r.stride, kStrideMax);
        return true;
    }

    // The versions one ring keeps at most: its `keep`, and what fits one
    // source's share at the size of its newest version, at least 3, besides
    // a provisional newest one.
    static std::size_t capacity(const ResourceRing& r) {
        const std::uint64_t one = r.versions.empty() ? 0 : r.versions.rbegin()->second.nbytes();
        const std::uint64_t by_bytes = one == 0 ? r.keep : std::max<std::uint64_t>(3, kHistorySourceBytes / one);
        return (std::size_t)std::min<std::uint64_t>(r.keep, by_bytes);
    }

    // Keeps one version: the same step again replaces it in its place; else
    // the provisional newest gives way, and the version is kept for good when
    // it is at least the stride after the newest kept one, else provisionally.
    // Then the ring thins while over its capacity, and the largest rings thin
    // while all resources pass their share.
    void keep_version(ResourceRing& r, ResourceVersion v) {
        r.published.reset();
        const std::int64_t step = v.step;
        if (const auto same = r.versions.find(step); same != r.versions.end()) {
            resource_bytes = resource_bytes - same->second.nbytes() + v.nbytes();
            r.versions.set(step, std::move(v));
            fit_budget(r, step);
            return;
        }
        // A thinned ring reserves its provisional slot for the latest step.
        // A late version cannot displace that step or fill a discarded interval.
        if (r.stride && !r.versions.empty() && step < r.versions.rbegin()->first) return;
        if (r.provisional && !r.versions.empty()) drop_version(r, std::prev(r.versions.end()));
        r.provisional = false;
        bool due = r.stride == 0 || r.versions.empty();
        if (!due) {
            const std::int64_t newest = r.versions.rbegin()->first;
            due = step > newest &&
                  static_cast<std::uint64_t>(step) - static_cast<std::uint64_t>(newest) >= static_cast<std::uint64_t>(r.stride);
        }
        resource_bytes += v.nbytes();
        r.versions.set(step, std::move(v));
        r.provisional = !due;
        while (r.committed() > capacity(r))
            if (!thin(r)) drop_version(r, r.versions.begin());   // a keep of 1 or 2
        fit_budget(r, step);
    }

    // Holds all resources to min(kHistoryResourceBytes, budget_bytes) after
    // `r` kept a version at `step`: the largest ring with three or more
    // versions thins first, then the largest ring with two or more drops its
    // oldest, and when every ring keeps one version, the version at `step` is
    // not kept.
    void fit_budget(ResourceRing& r, std::int64_t step) {
        const std::uint64_t resource_limit = std::min(kHistoryResourceBytes, budget_bytes);
        while (resource_bytes > resource_limit) {
            Shared<ResourceRing>* largest = nullptr;
            for (auto& [key, other] : data->resources)
                if (other->committed() >= 3 && (!largest || other->versions.bytes() > (*largest)->versions.bytes())) largest = &other;
            if (largest && thin(largest->edit())) continue;
            largest = nullptr;
            for (auto& [key, other] : data->resources)
                if (other->versions.size() >= 2 && (!largest || other->versions.bytes() > (*largest)->versions.bytes())) largest = &other;
            if (largest) {
                auto& victim = largest->edit();
                drop_version(victim, victim.versions.begin());
                continue;
            }
            if (auto it = r.versions.find(step); it != r.versions.end()) drop_version(r, it);
            r.provisional = false;
            break;
        }
    }

    // The cursor as a part reads it: the wanted step, within the steps that the part can serve. With no usable
    // sample in a required source, the part is live. A read writes nothing back, thus the wanted step holds for
    // each other instrument.
    CursorState cursor_of(const Part& p) const {
        CursorState c = cursor;
        std::optional<std::int64_t> first;
        if (const auto floor = cursor_floor(p)) {
            const auto add_first = [&](const auto& it, const auto& end) {
                if (it != end) first = first ? std::min(*first, it->first) : it->first;
            };
            for (const auto& [key, r] : data->rings)
                if (shows_steps(p, key, *r)) add_first(first_visible(p, key, *r, *floor), r->values.end());
            for (const auto& [_, r] : data->resources) add_first(r->versions.lower_bound(*floor), r->versions.end());
        }
        c.first = first.value_or(c.latest);
        if (!first && !p.scope.required.empty()) {
            c.live = true;
            c.playing = false;
        }
        c.step = c.live ? c.latest : std::max(c.step, c.first);
        return c;
    }

    CursorState set_cursor(const Part& p, const CursorState& wanted) {
        const KeptSteps kept = wanted.live ? KeptSteps() : steps_locked(p);
        cursor_set(kept, wanted, &cursor, &play);
        return cursor_of(p);
    }

    // A move by kept steps starts at the step that the part shows.
    CursorState step_cursor(const Part& p, std::int64_t count) {
        const KeptSteps all = steps_locked(p);
        if (all.empty() || count == 0) return cursor_of(p);
        cursor = cursor_of(p);
        cursor_step(all, count, &cursor, &play);
        return cursor_of(p);
    }

    // Clears the kept steps of every source and makes the cursor live, for a
    // new attachment or a new epoch.
    void reset() {
        pending_bytes = 0;
        for (auto& [id, r] : data->rings) r.edit().values.clear();
        for (auto& [key, resource] : data->resources) {
            auto& r = resource.edit();
            r.published.reset();
            r.versions.clear();
            r.stride = 0;
            r.provisional = false;
        }
        resource_bytes = 0;
        saved_instruments.clear();
        cursor.step = cursor.first = cursor.latest = 0;
        cursor.live = true;
        cursor.playing = false;
        play = 0;
    }

    bool raw_slot_available() const {
        // The wire protocol permits 256 streams per session.
        return std::count_if(data->rings.begin(), data->rings.end(), [](const auto& e) { return e.second->raw_view; }) < 256;
    }

    Ring* raw_ring(const std::string& catalog) {
        auto raw = data->rings.find(catalog);
        if (raw != data->rings.end()) return &raw->second.edit();
        if (!raw_slot_available()) return nullptr;
        Ring ring;
        ring.raw_view = true;
        ring.plan.catalog = catalog;
        ring.plan.declared = true;
        ring.depth = ring.plan.requested = raw_request(catalog);
        return &data->rings.emplace(catalog, std::move(ring)).first->second.edit();
    }

    // The raw ring of a stamped live series, made when absent, with the depth that the
    // project and the open blueprint ask now; true when a depth grew.
    bool series_raw_ring(const std::string& catalog_id, std::uint32_t kind) {
        if (catalog_id.rfind("live:", 0) != 0) return false;
        auto raw = data->rings.find(catalog_id);
        // Wire protocol limit: CALIPER_NET_MAX_VIEWS is 256 per session.
        const auto raw_count =
            std::count_if(data->rings.begin(), data->rings.end(), [](const auto& entry) { return entry.second->raw_view; });
        if (raw == data->rings.end() && raw_count < 256) {
            Ring ring;
            ring.raw_view = true;
            ring.series = true;
            ring.plan.catalog = catalog_id;
            ring.plan.declared = true;
            ring.plan.requested = raw_request(catalog_id);
            ring.depth = ring.plan.requested;
            raw = data->rings.emplace(catalog_id, std::move(ring)).first;
        }
        if (raw == data->rings.end()) return false;
        auto& target = raw->second.edit();
        target.series = true;
        target.kind = kind;
        target.dims.clear();
        const std::int64_t want = raw_request(catalog_id);
        if (want <= target.plan.requested) return false;
        target.plan.requested = want;
        return true;
    }

    // The reads of a part (StepHistory::at() and the others).
    std::optional<std::pair<std::int64_t, TensorData>> at(const Part& part, const std::string& source, std::int64_t step) const;
    WindowRead read_window(const Part& part, const std::string& source, std::int64_t lo, std::int64_t hi, std::size_t limit,
                           const WindowPart* has) const;
    std::vector<KeptSource> kept(const Part& part, std::map<std::string, std::int64_t>* latest) const;

    // Makes the rings of the active run fit the shown instruments, after a change of either.
    void fit_parts() {
        Rings before;
        before.swap(data->rings);
        std::map<std::string, std::map<std::string, Ring>> leaving;   // the evaluation rings, by instrument
        std::map<std::string, Ring> released;                         // the other rings, by source ID
        for (auto& [key, ring] : before) {
            if (ring->raw_view) {
                data->rings.emplace(key, std::move(ring));
                continue;
            }
            // The instrument of an edit that ended takes the rings that it needs, and the others go.
            if (is_edit(key.part)) continue;
            if (std::any_of(data->parts->begin(), data->parts->end(), [&](const Part& p) { return p.key == key.part; })) continue;
            // An evaluation answers the instrument that asked for it, so its raw ring mixes the replies
            // of every instrument at the same steps: only the instrument's own ring keeps its replies.
            // Every other ring rebuilds from its raw ring, which keeps the project's depth (rule G3).
            if (key.part.empty() || !caliper::is_on_demand_catalog(ring->plan.catalog)) released.emplace(key.id, std::move(ring.edit()));
            else if (ring->values.bytes() > 0) leaving[key.part].emplace(key.id, std::move(ring.edit()));
        }
        const auto saved_of = [&](const std::string& key) {
            return std::find_if(saved_instruments.begin(), saved_instruments.end(),
                                [&](const auto& item) { return item.first == key; });
        };
        for (auto& [key, saved] : leaving) {
            if (const auto old = saved_of(key); old != saved_instruments.end()) saved_instruments.erase(old);
            saved_instruments.emplace_back(key, std::move(saved));
        }
        for (Part& p : data->parts.edit()) {
            std::map<std::string, Ring> restored;
            if (const auto saved = saved_of(p.key); saved != saved_instruments.end()) {
                restored = std::move(saved->second);
                saved_instruments.erase(saved);
            }
            p.evaluation_sources.clear();
            p.shared.clear();
            for (const blueprint::Source& source : p.blueprint.sources) {
                std::optional<RingPlan> plan = plan_of(p.blueprint, source);
                if (!plan) continue;
                // Each logical source reads its role from the one complete raw record.
                if (!plan->evaluation_role.empty()) {
                    p.evaluation_sources.emplace(source.id, std::move(*plan));
                    continue;
                }
                Ring ring;
                const auto base = p.base.empty() ? data->rings.end() : data->rings.find({p.base, source.id});
                if (base != data->rings.end() && base->second->plan == *plan) {
                    p.shared.insert(source.id);
                    continue;
                }
                auto old = before.find({p.key, source.id});
                const auto saved = restored.find(source.id);
                const auto other = released.find(source.id);
                const auto raw = data->rings.find(plan->catalog);
                const bool evaluation = caliper::is_on_demand_catalog(plan->catalog);
                const bool series = raw != data->rings.end() && raw->second->series;
                // An implicit series reads the raw ring. A declared series rebuilds from it
                // when the previous source did not keep its own samples.
                const auto matches = [&](const Ring& existing) {
                    return existing.plan.catalog == plan->catalog && existing.plan.prefix == plan->prefix &&
                           (!series || evaluation || existing.plan.declared == plan->declared);
                };
                if (old == before.end() || !matches(*old->second)) old = before.find({edit_key(p.key), source.id});
                bool seed = !evaluation && raw != data->rings.end() && (!series || plan->declared);
                // The same chain keeps its steps, also when another instrument takes the place of the one before.
                const bool stays = old != before.end() && !old->second->raw_view && matches(*old->second);
                if (stays || (other != released.end() && matches(other->second))) {
                    ring = stays ? std::move(old->second.edit()) : other->second;
                    // A deeper source also needs the earlier steps in the raw ring.
                    seed = seed && plan->requested > ring.plan.requested;
                } else if (base != data->rings.end() && matches(*base->second)) {
                    // The edit changes only the depth.
                    ring = *base->second;
                    seed = seed && plan->requested > ring.plan.requested;
                } else if (saved != restored.end() && matches(saved->second)) {
                    ring = std::move(saved->second);
                } else {
                    ring.steps = prefix_steps(plan->prefix);
                }
                if (seed) {
                    KeptValues<TensorData>::Items older;
                    for (const auto& [step, value] : raw->second->values) {
                        if (ring.values.contains(step)) continue;
                        TensorData kept = value;
                        if (!ring.steps.empty()) {
                            TensorResult transformed = apply_transforms(value, ring.steps);
                            if (transformed.error) continue;
                            kept = std::move(transformed.tensor);
                        }
                        ring.shape = kept.shape();
                        ring.dtype = kept.dtype();
                        ring.step_bytes = kept.nbytes();
                        older.emplace_back(step, std::move(kept));
                    }
                    ring.values.set_all(std::move(older));
                }
                ring.plan = std::move(*plan);
                data->rings.insert_or_assign({p.key, source.id}, std::move(ring));
            }
        }
        // Each raw ring keeps what the project and the shown instruments ask now (rule G3), also the rings
        // of a run that becomes active again.
        for (auto& [key, ring] : data->rings) {
            if (ring->raw_view) ring.edit().plan.requested = raw_request(ring->plan.catalog);
            if (!ring->accepted) continue;
            auto full = ring->accepted->full, scores = ring->accepted->scores;
            for (auto* lane : {&full, &scores}) {
                // An instrument and its staged edit read one record. The larger depth serves both.
                std::size_t depth = 0, occlusion = 0;
                for (const Part& p : *data->parts) {
                    std::size_t own = 0;
                    for (const auto& [source, plan] : p.evaluation_sources) {
                        if (plan.catalog != lane->catalog) continue;
                        const auto limit = static_cast<std::size_t>(plan.requested);
                        if (plan.evaluation_role == "single.occlusion") occlusion = std::max(occlusion, limit);
                        else own = own ? std::min(own, limit) : limit;
                    }
                    depth = std::max(depth, own);
                }
                if (depth) lane->depth = depth;
                if (occlusion) lane->occlusion_depth = occlusion;
            }
            if (full == ring->accepted->full && scores == ring->accepted->scores) continue;
            auto list = std::make_shared<AcceptedEvaluations>(*ring->accepted);
            list->full = std::move(full);
            list->scores = std::move(scores);
            ring.edit().accepted = std::move(list);
        }
        // The shown instruments' instances of pieces, and the resource rings that still belong to them: a
        // removed program or another pinned piece drops a ring. The blueprint that a window shows decides before
        // its staged edit.
        pins = retained_pins;
        for (auto p = data->parts->rbegin(); p != data->parts->rend(); ++p)
            for (const blueprint::Program& program : p->blueprint.programs)
                if (program.piece) pins[p->blueprint.script_id(program.id)] = program.piece->hash;
        for (auto it = data->resources.begin(); it != data->resources.end();) {
            const auto pin = pins.find(it->second->program);
            auto next = std::next(it);
            if (pin == pins.end() || pin->second != it->second->pin) drop_ring(it);
            it = next;
        }
        apply_budget();
        restore_direct_windows();
        // The transport's speed applies when the blueprint opens or the option changes.
        std::optional<double> speed;
        for (const blueprint::Control& c : data->parts->front().blueprint.controls)
            if (c.kind == blueprint::ControlKind::transport) speed = c.options.speed.value_or(10.0);
        // Steps a second, 0.1 to 1,000 (design/instrument-interface.md, the transport's `speed`); not the
        // playback factor of a wire CURSOR, which is 1/16 to 64.
        if (speed && speed != blueprint_speed) cursor.speed = std::clamp(*speed, 0.1, 1000.0);
        blueprint_speed = speed;
        for (Part& p : data->parts.edit()) p.scope = cursor_sources(p.blueprint, p.values.get());
        // A blueprint whose sources and resources keep nothing any more starts live.
        bool any = false;
        for (const auto& [key, r] : data->rings) any = any || !r->values.empty();
        for (const auto& [key, r] : data->resources) any = any || !r->versions.empty();
        if (!any) {
            cursor.live = true;
            cursor.playing = false;
        }
        publish_ids();
        fit_inactive();
    }
};

namespace {

// The history behind a reader; null for a reader of a remote frame.
StepHistory* history_of(StepHistorySource& source) {
    if (auto* reader = dynamic_cast<InstrumentHistory*>(&source)) return &reader->history();
    return dynamic_cast<StepHistory*>(&source);
}

const StepHistory* history_of(const StepHistorySource& source) {
    if (const auto* reader = dynamic_cast<const InstrumentHistory*>(&source)) return &reader->history();
    return dynamic_cast<const StepHistory*>(&source);
}

}  // namespace

const AcceptedEvaluations::Record* AcceptedEvaluations::at(std::int64_t cursor) const {
    const Record* best = nullptr;
    std::int64_t position = -1;
    for (const auto& record : records) {
        const auto first = std::max(record.full_step, record.scores_step);
        if (first <= cursor && first >= position) {
            best = &record;
            position = first;
        }
    }
    return best;
}

void AcceptedEvaluations::replace(Record record) {
    auto previous = std::find_if(records.begin(), records.end(),
        [&](const Record& r) { return r.combined() == record.combined() && r.scores_step == record.scores_step; });
    if (previous != records.end()) {
        if (previous->scores_id == record.scores_id) return;
        records.erase(previous);
    }
    records.push_back(std::move(record));
}

bool AcceptedEvaluations::claim(StepHistorySource& history, const std::string& run, const Live& current) {
    auto* source = history_of(history);
    if (!source || !full.depth || !scores.depth || full.catalog == scores.catalog ||
        !is_owned_evaluation_catalog(full.catalog) || !is_owned_evaluation_catalog(scores.catalog)) return false;
    auto& h = *source->impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    h.edit();
    if (h.run != run) return false;
    auto* ring = h.raw_ring(scores.catalog);
    if (!ring || !ring->raw_view) return false;
    const bool first = !ring->accepted;
    if (!first && ring->accepted->full.catalog != full.catalog) return false;
    auto list = std::make_shared<AcceptedEvaluations>(first ? AcceptedEvaluations{full, scores, std::move(records)}
                                                            : *ring->accepted);
    list->show(current);
    ring->accepted = std::move(list);
    if (first) h.update_pairs();
    return true;
}

void AcceptedEvaluations::accept(StepHistorySource& history, const std::string& run, Record record,
                                 const Live& current, bool stamped) const {
    auto* source = history_of(history);
    if (!source) return;
    auto& h = *source->impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    h.edit();
    const auto ring = h.data->rings.find(scores.catalog);
    if (h.run != run || ring == h.data->rings.end()) return;
    auto& accepted = ring->second.edit().accepted;
    if (!accepted || accepted->full.catalog != full.catalog) return;
    const auto list = std::make_shared<AcceptedEvaluations>(*accepted);
    accepted = list;
    list->show(current);
    if (!stamped || record.full_step < 0) return;
    if (record.combined()) {
        // The receiver leaves this frame with the watch. Commit the raw
        // step and its validated roles together, before the budget check.
        // A same-step replacement then costs just one packed allocation.
        auto* raw = h.raw_ring(full.catalog);
        if (!raw || !raw->raw_view) return;
        const auto step = record.full_step;
        const TensorData& frame = record.full;
        raw->values.set(step, frame);
        raw->kind = CALIPER_NET_KIND_HEATMAP;
        raw->shape = frame.shape();
        raw->dtype = frame.dtype();
        const bool resized = !raw->depth || frame.nbytes() > raw->step_bytes;
        list->replace(std::move(record));
        if (!resized) h.trim(*raw);
        if (resized || h.prune_pairs() || (h.pending_bytes && h.bytes() > h.budget_bytes)) h.apply_budget();
        h.fit_inactive();
        h.cursor.latest = std::max(h.cursor.latest, step);
        return;
    }
    if (!h.retains(list->full, record.full_step) || !h.retains(list->scores, record.scores_step)) return;
    list->replace(std::move(record));
    h.update_pairs();
}

std::shared_ptr<const EvaluationHistory> AcceptedEvaluations::snapshot(const StepHistory& history,
                                                                       const std::string& catalog) {
    const auto& h = *history.impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    const auto found = h.data->rings.find(catalog);
    const auto* ring = found == h.data->rings.end() ? nullptr : found->second.get();
    const bool can_claim = ring ? ring->raw_view : h.raw_slot_available();
    const auto accepted = h.accepted_for(catalog);
    // The live selection ends with its controller, and no call tells the history. Thus each read looks at it.
    TensorData selected;
    if (const auto current = accepted ? accepted->live.lock() : nullptr; current && current->pair) {
        if (catalog == current->full) selected = current->pair->full;
        else if (!current->pair->combined()) selected = current->pair->scores;
    }
    if (const auto last = h.evaluations.find(catalog); last != h.evaluations.end()) {
        const auto part = last->second.part.lock();
        // The mark does not tell that the oldest values left, but their number does.
        const auto same_values = [&] {
            if (!ring) return part->raw.empty();
            return !ring->values.changed_from(last->second.values) && ring->values.size() == part->raw.size();
        };
        if (part && part->can_claim == can_claim && part->accepted == accepted &&
            part->selected.data() == selected.data() && same_values()) return part;
    }
    auto part = std::make_shared<const EvaluationHistory>(
        EvaluationHistory{can_claim, ring ? ring->values : KeptValues<TensorData>(), accepted, std::move(selected)});
    for (auto it = h.evaluations.begin(); it != h.evaluations.end();)
        it = it->second.part.expired() ? h.evaluations.erase(it) : std::next(it);
    h.evaluations[catalog] = {part, ring ? ring->values.mark() : RingMark{}};
    return part;
}

std::optional<AcceptedEvaluations::Selection> AcceptedEvaluations::select(
    const StepHistorySource& history, const std::string& catalog, std::optional<std::int64_t> cursor) {
    const auto* source = history_of(history);
    if (!source) return {};
    const auto& h = *source->impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    const auto list = h.accepted_for(catalog);
    if (!list) return {};
    if (!cursor) {
        if (auto current = list->live.lock()) return *current;
        if (!list->shows_none) return {};
        return Selection{list->full.catalog, list->scores.catalog, {}};
    }
    Selection selected{list->full.catalog, list->scores.catalog, {}};
    if (const auto* record = list->at(*cursor)) selected.pair = *record;
    return selected;
}

StepHistory::StepHistory(std::uint64_t budget_bytes) : impl_(std::make_shared<Impl>()) {
    impl_->budget_bytes = budget_bytes > 0 ? budget_bytes : kHistoryBudgetFloorBytes;
    std::lock_guard<std::mutex> lock(registry_mutex());
    registry()[this] = impl_->ids;
}

StepHistory::~StepHistory() {
    if (auto origin = impl_->owner) {
        std::lock_guard<std::mutex> lock(origin->mutex);
        origin->visits += impl_->visits;
        if (origin->data == impl_->data) origin->evaluations = std::move(impl_->evaluations);
        impl_->data.reset();
    }
    std::lock_guard<std::mutex> lock(registry_mutex());
    registry().erase(this);
}

std::uint64_t StepHistory::budget_bytes() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->budget_bytes;
}

void StepHistory::configure(const blueprint::Blueprint& blueprint, const std::string& instrument_id,
                            const ValueStore* values) {
    // The caller keeps the values alive.
    show({HistoryInstrument{instrument_id, blueprint, {std::shared_ptr<const void>{}, values}}});
}

void StepHistory::show(std::vector<HistoryInstrument> instruments) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->edit();
    std::vector<Impl::Part> parts(instruments.size());
    for (std::size_t i = 0; i < instruments.size(); ++i) {
        parts[i].key = std::move(instruments[i].key);
        if (instruments[i].edit) {
            parts[i].base = parts[i].key;
            parts[i].key = Impl::edit_key(parts[i].base);
        }
        parts[i].blueprint = std::move(instruments[i].blueprint);
        parts[i].values = std::move(instruments[i].values);
        parts[i].depths = requested_depths(parts[i].blueprint);
    }
    if (parts.empty()) parts.resize(1);
    // The list of an instrument that stays is the same one while its steps are.
    for (Impl::Part& part : parts)
        for (Impl::Part& before : impl_->data->parts.edit())
            if (before.key == part.key) part.steps = std::move(before.steps);
    impl_->data->parts = std::move(parts);
    impl_->fit_parts();
}

void StepHistory::forget(const std::string& instrument) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto drop = [&](Impl& run) {
        auto& saved = run.saved_instruments;
        saved.erase(std::remove_if(saved.begin(), saved.end(), [&](const auto& item) { return item.first == instrument; }),
                    saved.end());
    };
    drop(*impl_);
    for (auto& [_, run] : impl_->inactive) {
        drop(*run);
        for (auto it = run->data->rings.begin(); it != run->data->rings.end();)
            it = !it->second->raw_view && (it->first.part == instrument || it->first.part == Impl::edit_key(instrument))
                     ? run->data->rings.erase(it) : std::next(it);
    }
}

void StepHistory::select_run(const std::string& run) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (run == impl_->run) return;
    impl_->edit();
    ++impl_->epochs;
    auto previous = std::make_unique<Impl>();
    impl_->swap_run(*previous);
    for (auto it = impl_->inactive.begin(); it != impl_->inactive.end(); ++it) {
        if (it->first != run) continue;
        impl_->swap_run(*it->second);
        impl_->inactive.erase(it);
        break;
    }
    if (!impl_->run.empty()) impl_->inactive.emplace_back(impl_->run, std::move(previous));
    impl_->run = run;
    impl_->fit_inactive();
    impl_->fit_parts();
}

std::string StepHistory::run() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->run;
}

std::uint64_t StepHistory::retained_bytes() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto total = impl_->bytes() + impl_->saved_instrument_bytes();
    for (const auto& [_, saved] : impl_->inactive) total += saved->bytes();
    return total;
}

std::map<std::string, StepHistory::RetainedView> StepHistory::latest_views() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    std::map<std::string, RetainedView> out;
    for (const auto& [key, ring] : impl_->data->rings)
        if (ring->raw_view && !ring->values.empty())
            out.emplace(key.id, RetainedView{ring->values.rbegin()->first, ring->values.rbegin()->second, ring->kind, ring->dims});
    return out;
}

void StepHistory::clear() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->edit();
    ++impl_->epochs;
    impl_->reset();
    impl_->inactive.clear();
    for (auto it = impl_->data->rings.begin(); it != impl_->data->rings.end();)
        if (it->second->raw_view) it = impl_->data->rings.erase(it);
        else ++it;
    impl_->publish_ids();
}

void StepHistory::retain_programs(const std::vector<blueprint::Program>& programs) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->retained_pins.clear();
    for (const auto& program : programs)
        if (program.piece) {
            impl_->retained_pins[program.id] = program.piece->hash;
            impl_->pins[program.id] = program.piece->hash;
        }
}

void StepHistory::retain_depths(std::map<std::string, std::int64_t> depths) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (depths == impl_->project_depths) return;
    impl_->edit();
    impl_->project_depths = std::move(depths);
    for (auto& [id, ring] : impl_->data->rings)
        if (ring->raw_view) ring.edit().plan.requested = impl_->raw_request(ring->plan.catalog);
    impl_->apply_budget();
}

void StepHistory::append(const std::string& catalog_id, std::int64_t step, const TensorData& value) {
    append_to(catalog_id, step, value, false);
}

void StepHistory::append_series(const std::string& catalog_id, std::int64_t step, double value) {
    TensorResult one = TensorData::allocate(DType::f32, {});
    if (one.error) return;
    *reinterpret_cast<float*>(one.tensor.mutable_data()) = static_cast<float>(value);
    append_to(catalog_id, step, one.tensor, true);
}

void StepHistory::append_view(const std::string& catalog_id, std::int64_t step,
                              const TensorData& value, bool series, std::uint32_t kind, std::vector<std::string> dims) {
    if (is_owned_evaluation_catalog(catalog_id)) {
        const auto measured = evaluation_frame_step(value);
        if (!measured || *measured < 0 || series) return;
        step = *measured;
    }
    if (!series) return append_to(catalog_id, step, value, false, true, kind, std::move(dims));
    if (value.numel() == 0) return;
    TensorResult one = TensorData::allocate(DType::f32, {});
    if (one.error) return;
    *reinterpret_cast<float*>(one.tensor.mutable_data()) = static_cast<float>(value.element(value.numel() - 1));
    append_to(catalog_id, step, one.tensor, true, true, kind, {});
}

bool StepHistory::reserve_frames(const std::string& catalog_id, std::uint64_t bytes) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->edit();
    if (bytes > kHistorySourceBytes || bytes > impl_->budget_bytes - std::min(impl_->resource_bytes, impl_->budget_bytes))
        return false;
    if (bytes == impl_->pending_bytes) return true;
    // A snapshot may precede the first column. Charge its direct bindings
    // once before the reservation can evict that snapshot.
    if (auto raw = impl_->data->rings.find(catalog_id); bytes && raw != impl_->data->rings.end() && raw->second->raw_view) {
        auto& ring = raw->second.edit();
        ring.archive = true;
        ring.plan.requested = blueprint::limits::kHistorySteps;
    }
    impl_->pending_bytes = bytes;
    if (bytes == 0 || impl_->bytes() > impl_->budget_bytes) {
        impl_->apply_budget();
    }
    impl_->fit_inactive();
    return true;
}

void StepHistory::forget_view(const std::string& catalog_id) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->edit();
    // A replay after view loss still needs a receipt in this run.
    const auto raw = impl_->data->rings.find(catalog_id);
    if (raw != impl_->data->rings.end() && !raw->second->accepted) impl_->data->rings.erase(raw);
    for (auto& [_, ring] : impl_->data->rings) {
        if (ring->plan.catalog != catalog_id) continue;
        ring.edit().values.clear();
    }
    impl_->apply_budget();
    impl_->publish_ids();
}

void StepHistory::refill_view(const std::string& catalog_id, std::uint32_t kind,
                              const std::map<std::int64_t, TensorData>& frames, std::uint64_t pending_bytes) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->edit();
    impl_->pending_bytes = pending_bytes;
    if (frames.empty()) return;
    auto& raw = impl_->data->rings[catalog_id].edit();
    const bool first = !raw.archive;
    raw.raw_view = raw.archive = raw.plan.declared = true;
    raw.plan.catalog = catalog_id;
    raw.plan.requested = blueprint::limits::kHistorySteps;
    raw.kind = kind;
    if (first) raw.depth = raw.plan.requested;
    // Merge whole matrices by stamp. Every direct binding shares the same
    // immutable allocation. A late column never rewinds other sources.
    for (auto& [id, source] : impl_->data->rings) {
        if (source->plan.catalog != catalog_id) continue;
        auto& ring = source.edit();
        for (const auto& [step, value] : frames) {
            TensorData kept = value;
            if (!ring.steps.empty()) {
                auto result = apply_transforms(value, ring.steps);
                if (result.error) continue;
                kept = std::move(result.tensor);
            }
            ring.shape = kept.shape();
            ring.dtype = kept.dtype();
            ring.values.set(step, std::move(kept));
        }
    }
    impl_->apply_budget();
    impl_->fit_inactive();
    if (!raw.values.empty()) impl_->cursor.latest = std::max(impl_->cursor.latest, raw.values.rbegin()->first);
    if (first) impl_->publish_ids();
}

std::uint64_t StepHistory::epoch() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->epochs;
}

bool StepHistory::series_events(const std::string& catalog_id, std::uint32_t kind,
                                        const SeriesCorrections& corrections, const std::vector<std::int64_t>& tail,
                                        const std::vector<float>& tail_values, std::uint64_t seen_epoch) {
    constexpr std::int64_t absent = std::numeric_limits<std::int64_t>::min();
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->epochs != seen_epoch) return false;
    impl_->edit();
    bool resized = impl_->series_raw_ring(catalog_id, kind);
    std::vector<Impl::Ring*> targets;
    for (auto& [id, r] : impl_->data->rings)
        if (r->plan.catalog == catalog_id && r->plan.declared) targets.push_back(&r.edit());
    if (targets.empty()) return true;
    // Keeps one value of the series at its step in every ring, as append() keeps a value.
    const auto keep = [&](std::int64_t step, float sample, bool trims) {
        for (Impl::Ring* rp : targets) {
            TensorResult one = TensorData::allocate(DType::f32, {});
            if (one.error) continue;
            *reinterpret_cast<float*>(one.tensor.mutable_data()) = sample;
            TensorData kept = std::move(one.tensor);
            if (!rp->steps.empty()) {
                TensorResult t = apply_transforms(kept, rp->steps);
                if (t.error) continue;
                kept = std::move(t.tensor);
            }
            rp->shape = kept.shape();
            rp->dtype = kept.dtype();
            if (kept.nbytes() > rp->step_bytes) {
                rp->step_bytes = kept.nbytes();
                resized = true;
            }
            rp->values.set(step, std::move(kept));
            if (trims && !resized) impl_->trim(*rp);
        }
        if (resized) {
            impl_->apply_budget();
            resized = false;
        }
        impl_->cursor.latest = std::max(impl_->cursor.latest, step);
    };
    for (const auto& [step, sample] : corrections.values) {
        if (sample) {
            keep(step, *sample, true);
            continue;
        }
        for (Impl::Ring* rp : targets)
            if (const auto old = rp->values.find(step); old != rp->values.end()) rp->values.erase(old);
        impl_->cursor.latest = std::max(impl_->cursor.latest, step);
    }
    // A stamp identifies a sample in this run. A later index at the
    // same step replaces that sample before the depth limit applies.
    const std::size_t count = std::min(tail.size(), tail_values.size());
    for (std::size_t i = 0; i < count; ++i) {
        if (tail[i] == absent) continue;
        keep(tail[i], tail_values[i], false);
    }
    for (Impl::Ring* rp : targets) impl_->trim(*rp);
    if (resized) impl_->apply_budget();
    if (!corrections.values.empty() || count != 0) {
        impl_->fit_inactive();
    }
    return true;
}

SeriesSync StepHistory::sync_series(const std::string& catalog_id, std::uint32_t kind,
                                    const std::vector<std::int64_t>& steps, const std::vector<float>& values,
                                    std::size_t changed_from, std::uint64_t seen_epoch) {
    SeriesSync out;
    const std::size_t n = std::min(steps.size(), values.size());
    changed_from = std::min(changed_from, n);
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->edit();
    if (impl_->epochs != seen_epoch) {
        out.skipped = true;
        return out;
    }
    bool resized = impl_->series_raw_ring(catalog_id, kind);
    std::vector<Impl::Ring*> targets;
    for (auto& [id, r] : impl_->data->rings)
        if (r->plan.catalog == catalog_id && r->plan.declared) targets.push_back(&r.edit());
    if (targets.empty() || n == 0) return out;
    if (resized) impl_->apply_budget();

    // The steps of the content that a ring of this depth keeps: the newest ones.
    const auto kept_from = [&](const Impl::Ring& r, std::size_t count) {
        const std::size_t depth = r.depth > 0 ? static_cast<std::size_t>(r.depth) : 0;
        return count - std::min(count, depth);
    };
    // Whether the ring holds the first `count` entries. The ring's steps of the
    // epoch come from this function, which never leaves a hole between two of
    // them, so the two ends and the number of steps decide it. A ring can hold
    // other steps too (older ones, and steps of the run before a restart).
    const auto complete = [&](const Impl::Ring& r, std::size_t count) {
        if (r.sync_failed) return true;
        const std::size_t from = kept_from(r, count);
        if (from == count) return true;
        return r.values.size() >= count - from && r.values.contains(steps[count - 1]) &&
               r.values.contains(steps[from]);
    };
    bool touched = false;
    const auto read = [&](Impl::Ring& r, std::size_t i, KeptValues<TensorData>::Items& news) {
        const auto old = r.values.find(steps[i]);
        if (r.steps.empty() && old != r.values.end() && old->second.valid() && old->second.rank() == 0 &&
            old->second.dtype() == DType::f32 && *reinterpret_cast<const float*>(old->second.data()) == values[i])
            return;
        TensorResult one = TensorData::allocate(DType::f32, {});
        if (one.error) return;   // the next sync finds the ring incomplete and sets the step again
        *reinterpret_cast<float*>(one.tensor.mutable_data()) = values[i];
        TensorData kept = std::move(one.tensor);
        if (!r.steps.empty()) {
            TensorResult t = apply_transforms(kept, r.steps);
            if (t.error) {   // a value this chain cannot reduce is not kept
                r.sync_failed = true;
                return;
            }
            kept = std::move(t.tensor);
        }
        touched = true;
        r.shape = kept.shape();
        r.dtype = kept.dtype();
        if (kept.nbytes() > r.step_bytes) {
            r.step_bytes = kept.nbytes();
            resized = true;
        }
        news.emplace_back(steps[i], std::move(kept));
    };
    resized = false;
    for (Impl::Ring* rp : targets) {
        Impl::Ring& r = *rp;
        const std::size_t known = changed_from > 0 && complete(r, changed_from) ? changed_from : 0;
        KeptValues<TensorData>::Items news;
        for (std::size_t i = std::max(known, kept_from(r, n)); i < n; ++i) read(r, i, news);
        r.values.set_all(std::move(news));
        impl_->trim(r);
    }
    if (resized) impl_->apply_budget();
    bool every = true;
    for (const Impl::Ring* rp : targets) {
        if (rp->depth > 0 && rp->values.empty()) every = false;
        if (!rp->values.empty())
            out.first_kept = out.first_kept ? std::max(*out.first_kept, rp->values.begin()->first)
                                            : rp->values.begin()->first;
    }
    if (!every) out.first_kept.reset();
    for (const Impl::Ring* rp : targets) {
        const std::size_t wanted = std::min<std::size_t>(n, rp->plan.requested > 0 ? rp->plan.requested : 0);
        const std::size_t depth = rp->depth > 0 ? static_cast<std::size_t>(rp->depth) : 0;
        if (depth >= wanted) continue;
        const std::int64_t first = steps[n - std::max<std::size_t>(depth, 1)];
        out.budget_first = out.budget_first ? std::max(*out.budget_first, first) : first;
    }
    if (!touched) return out;
    impl_->cursor.latest = std::max(impl_->cursor.latest, steps[n - 1]);
    impl_->fit_inactive();
    return out;
}

void StepHistory::append_to(const std::string& catalog_id, std::int64_t step, const TensorData& value,
                            bool declared_only, bool retain_view, std::uint32_t kind, std::vector<std::string> dims) {
    if (!value.valid()) return;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->edit();
    bool resized = false;
    if (retain_view && catalog_id.rfind("live:", 0) == 0) {
        // An evaluation view keeps only its newest reply: no ring seeds from
        // it, and a reader that states no history reads only the newest.
        const bool evaluation = caliper::is_on_demand_catalog(catalog_id);
        if (auto* raw = impl_->raw_ring(catalog_id)) {
            raw->series = declared_only;
            raw->kind = kind;
            raw->dims = std::move(dims);
            for (const auto& [id, ring] : impl_->data->rings)
                if (!evaluation && !ring->raw_view && ring->plan.catalog == catalog_id &&
                    ring->plan.requested > raw->plan.requested) {
                    raw->plan.requested = std::max(raw->plan.requested, ring->plan.requested);
                    resized = true;
                }
        }
    }
    bool wanted = false;
    for (const auto& [id, r] : impl_->data->rings)
        wanted = wanted || (r->plan.catalog == catalog_id && (!declared_only || r->plan.declared));
    if (!wanted) return;
    const bool paired = is_owned_evaluation_catalog(catalog_id) && impl_->accepted_for(catalog_id);
    for (auto& [id, ring] : impl_->data->rings) {
        if (ring->plan.catalog != catalog_id || (declared_only && !ring->plan.declared)) continue;
        TensorData kept = value;
        if (!ring->steps.empty()) {
            TensorResult t = apply_transforms(value, ring->steps);
            if (t.error) continue;   // a value this chain cannot reduce is not kept
            kept = std::move(t.tensor);
        }
        auto& r = ring.edit();
        r.shape = kept.shape();
        r.dtype = kept.dtype();
        if (kept.nbytes() > r.step_bytes) {
            r.step_bytes = kept.nbytes();
            resized = true;
        }
        r.values.set(step, std::move(kept));
        // A displaced frame can cost the last slot. Once it is gone,
        // measure the next packet before applying that old zero depth.
        if (paired && !r.depth) resized = true;
        else impl_->trim(r);
    }
    if (resized || (paired && impl_->prune_pairs()) ||
        (impl_->pending_bytes && impl_->bytes() > impl_->budget_bytes)) impl_->apply_budget();
    impl_->fit_inactive();
    impl_->cursor.latest = std::max(impl_->cursor.latest, step);
}

void StepHistory::append_resource(const std::string& program, const std::string& resource, std::uint32_t keep,
                                  std::vector<ResourceField> fields, ResourceVersion version) {
    if (!version.bytes) return;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->edit();
    const auto pin = impl_->pins.find(program);
    if (pin == impl_->pins.end()) return;   // not an instance of a piece in the open blueprint
    const std::string key = program + "/" + resource;
    auto it = impl_->data->resources.find(key);
    if (it != impl_->data->resources.end() && it->second->pin != pin->second) {
        impl_->drop_ring(it);
        it = impl_->data->resources.end();
    }
    if (it == impl_->data->resources.end()) {
        // A resource name that no piece could publish this many of is not kept.
        std::size_t of_program = 0;
        for (const auto& [k, ring] : impl_->data->resources) of_program += ring->program == program ? 1 : 0;
        if (of_program >= kResourceRingsPerProgram || impl_->data->resources.size() >= kResourceRingsMax) return;
        Impl::ResourceRing ring;
        ring.program = program;
        ring.pin = pin->second;
        it = impl_->data->resources.emplace(key, std::move(ring)).first;
    }
    Impl::ResourceRing& r = it->second.edit();
    r.keep = keep == 0 ? kResourceKeepDefault : std::min(keep, kResourceKeepMax);
    r.fields = std::move(fields);
    const std::int64_t step = version.step;
    version.serial = ++impl_->resource_serial;
    impl_->keep_version(r, std::move(version));
    std::uint64_t source_bytes = 0;
    for (const auto& [id, ring] : impl_->data->rings) source_bytes += ring->values.bytes() + ring->displaced;
    if (source_bytes + impl_->resource_bytes > impl_->budget_bytes) impl_->apply_budget();
    impl_->fit_inactive();
    impl_->cursor.latest = std::max(impl_->cursor.latest, step);
}

std::optional<ResourceVersion> StepHistory::resource_at(const std::string& key, std::int64_t step) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->resource_at(impl_->data->parts->front(), key, step);
}

std::vector<ResourceVersion> StepHistory::resource_versions(const std::string& key) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->resource_versions(impl_->data->parts->front(), key);
}

std::vector<KeptResource> StepHistory::kept_resources() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->kept_resources(impl_->data->parts->front());
}

namespace {

TensorData project_evaluation(const TensorData& frame, const RingPlan& plan) {
    auto selected = read_evaluation_tensor(frame, plan.evaluation_role);
    if (!selected.tensor.valid() || plan.prefix.empty()) return std::move(selected.tensor);
    TensorResult result = apply_transforms(selected.tensor, prefix_steps(plan.prefix));
    return std::move(result.tensor);
}

}  // namespace

std::optional<std::pair<std::int64_t, TensorData>> StepHistory::at(const std::string& source,
                                                                    std::int64_t step) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->at(impl_->data->parts->front(), source, step);
}

std::optional<std::pair<std::int64_t, TensorData>> StepHistory::Impl::at(const Part& part, const std::string& source,
                                                                          std::int64_t step) const {
    const auto projection = part.evaluation_sources.find(source);
    const bool scoped = projection != part.evaluation_sources.end();
    const Ring* ring = ring_of(part, scoped ? projection->second.catalog : source);
    if (!ring || ring->values.empty()) return std::nullopt;
    const auto& values = ring->values;
    const auto first = scoped ? first_of(*ring, projection->second.requested) : values.begin();
    auto v = values.upper_bound(step);
    if (v == values.begin() || v == first) return std::nullopt;
    --v;
    if (v->first < first->first) return std::nullopt;
    if (!scoped) return std::make_pair(v->first, v->second);
    TensorData tensor = project_evaluation(v->second, projection->second);
    if (!tensor.valid()) return std::nullopt;
    return std::make_pair(v->first, std::move(tensor));
}

WindowRead StepHistory::read_window(const std::string& source, std::int64_t lo, std::int64_t hi, std::size_t limit,
                                    const WindowPart* has) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->read_window(impl_->data->parts->front(), source, lo, hi, limit, has);
}

WindowRead StepHistory::Impl::read_window(const Part& part, const std::string& source, std::int64_t lo, std::int64_t hi,
                                          std::size_t limit, const WindowPart* has) const {
    WindowRead out;
    const auto projection = part.evaluation_sources.find(source);
    const bool scoped = projection != part.evaluation_sources.end();
    const Ring* ring = ring_of(part, scoped ? projection->second.catalog : source);
    if (!ring || lo > hi) return out;
    const auto& values = ring->values;
    const auto value_of = [&](const auto& at) { return scoped ? project_evaluation(at->second, projection->second) : at->second; };
    const auto end = values.upper_bound(hi);
    auto begin = std::max(scoped ? first_of(*ring, projection->second.requested) : values.begin(), values.lower_bound(lo));
    if (begin >= end) return out;
    if (static_cast<std::size_t>(end - begin) > limit) begin = end - static_cast<std::ptrdiff_t>(limit);
    out.mark = values.mark();
    // The reader has the values from `had` to before `news`.
    auto had = end, news = end;
    if (has && has->mark.ring == out.mark.ring) {
        out.from = values.changed_from(has->mark);
        had = values.lower_bound(has->first);
        news = out.from ? values.lower_bound(*out.from) : values.end();
        // A window that starts earlier than the last one needs all values again.
        if (had > begin && had < news) {
            ++visits;
            const TensorData before = value_of(std::prev(had));
            if (before.valid() && before.shape() == has->shape && before.dtype() == has->dtype) had = news = end;
        }
    }
    // A stack has one shape, thus the window starts after the newest value of another shape.
    const TensorData* like = nullptr;
    auto at = end;
    for (; at > begin; --at) {
        if (at > had && at <= news && (!like || (like->shape() == has->shape && like->dtype() == has->dtype))) {
            out.all = false;
            at = std::max(begin, had);
            break;
        }
        ++visits;
        TensorData tensor = value_of(std::prev(at));
        if (!tensor.valid() || (like && (tensor.shape() != like->shape() || tensor.dtype() != like->dtype()))) break;
        out.values.emplace_back(std::prev(at)->first, std::move(tensor));
        like = &out.values.front().second;
    }
    out.count = static_cast<std::size_t>(end - at);
    if (!out.count) return out;
    out.first = at->first;
    std::reverse(out.values.begin(), out.values.end());
    return out;
}

std::optional<RetainedEvaluation> StepHistory::evaluation_at(const std::string& catalog, std::int64_t step) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto it = impl_->data->rings.find(catalog);
    if (it == impl_->data->rings.end()) return std::nullopt;
    const auto& values = it->second->values;
    const auto next = values.upper_bound(step);
    if (next == values.begin()) return std::nullopt;
    const auto kept = std::prev(next);
    return RetainedEvaluation{kept->first, static_cast<std::size_t>(std::distance(kept, values.end())), kept->second};
}

std::vector<KeptSource> StepHistory::kept(std::map<std::string, std::int64_t>* latest) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->kept(impl_->data->parts->front(), latest);
}

std::vector<KeptSource> StepHistory::Impl::kept(const Part& part, std::map<std::string, std::int64_t>* latest) const {
    std::vector<KeptSource> out;
    if (latest) latest->clear();
    for (const auto& [key, ring] : data->rings) {
        const Ring& r = *ring;
        if (!r.raw_view && !owns(part, key)) continue;
        if (latest && !r.values.empty()) latest->emplace(key.id, r.values.rbegin()->first);
        if (r.raw_view) continue;
        KeptSource k;
        k.id = key.id;
        if (!r.values.empty()) {
            k.first = r.values.begin()->first;
            k.last = r.values.rbegin()->first;
        }
        k.steps = (std::int64_t)r.values.size();
        k.requested = r.plan.requested;
        k.bytes = r.values.bytes();
        k.note = r.note;
        out.push_back(std::move(k));
    }
    for (const auto& [id, plan] : part.evaluation_sources) {
        KeptSource k;
        k.id = id;
        k.requested = plan.requested;
        const auto raw = data->rings.find(plan.catalog);
        if (raw != data->rings.end() && !raw->second->values.empty()) {
            const auto& ring = *raw->second;
            const auto first = first_of(ring, plan.requested);
            k.first = first->first;
            k.last = ring.values.rbegin()->first;
            k.steps = std::min<std::int64_t>(ring.values.size(), plan.requested);
            // The packed ring owns the allocation. Each role shares its storage.
            if (ring.depth < plan.requested)
                k.note = budget_note(id, ring.depth, plan.requested, ring.step_bytes, budget_bytes);
        }
        out.push_back(std::move(k));
    }
    return out;
}

std::uint64_t StepHistory::visited_steps() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->visits;
}

KeptSteps StepHistory::kept_steps() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->refresh_cursor_scope();
    return impl_->steps_locked(impl_->data->parts->front());
}

CursorState StepHistory::cursor() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->refresh_cursor_scope();
    return impl_->cursor_of(impl_->data->parts->front());
}

CursorSteps StepHistory::cursor_steps() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->refresh_cursor_scope();
    return {impl_->cursor_of(impl_->data->parts->front()), impl_->steps_locked(impl_->data->parts->front())};
}

CursorState StepHistory::set_cursor(const CursorState& wanted) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->refresh_cursor_scope();
    return impl_->set_cursor(impl_->data->parts->front(), wanted);
}

CursorState StepHistory::step_cursor(std::int64_t count) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->refresh_cursor_scope();
    return impl_->step_cursor(impl_->data->parts->front(), count);
}

void StepHistory::tick(double seconds) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->refresh_cursor_scope();
    // The windows share one cursor. An instrument whose steps start later shows its first one until the play is
    // there, thus the play moves from the earliest step that an instrument shows.
    std::optional<CursorState> earliest;
    for (const Impl::Part& part : *impl_->data->parts) {
        const CursorState shown = impl_->cursor_of(part);
        if (shown.playing && (!earliest || shown.step < earliest->step)) earliest = shown;
    }
    if (!earliest) return;
    impl_->cursor = *earliest;
    cursor_tick(seconds, &impl_->cursor, &impl_->play);
}

std::unique_ptr<StepHistory> StepHistory::read_view() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->refresh_cursor_scope();
    auto view = std::make_unique<StepHistory>(impl_->budget_bytes);
    Impl& read = *view->impl_;
    const Impl& source = *impl_;
    read.run = source.run;
    read.epochs = source.epochs;
    read.cursor = source.cursor;
    read.play = source.play;
    read.blueprint_speed = source.blueprint_speed;
    read.resource_serial = source.resource_serial;
    read.resource_bytes = source.resource_bytes;
    read.pins = source.pins;
    read.retained_pins = source.retained_pins;
    read.project_depths = source.project_depths;
    read.evaluations = source.evaluations;
    for (const auto& part : *source.data->parts) read.lists.emplace(part.key, source.steps_locked(part));
    // Publish lazy resource lists before any reader can see the shared rings.
    for (const auto& [_, ring] : source.data->resources) ring->publish();
    for (const auto& [_, ring] : source.data->rings)
        if (ring->accepted)
            if (auto selection = ring->accepted->live.lock()) read.selections.push_back(std::move(selection));
    read.owner = impl_;
    read.data = source.data;
    return view;
}

std::optional<StepHistory::Root> StepHistory::retained_root(const std::string& catalog) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto it = impl_->data->rings.find(catalog);
    if (it == impl_->data->rings.end() || !it->second->raw_view || it->second->series) return {};
    const auto& values = it->second->values;
    if (values.empty()) return {};
    const auto& [step, tensor] = *values.rbegin();
    return Root{step, tensor, values.revision()};
}

bool StepHistory::arrived_after_read(const std::string& catalog) const {
    const auto& origin = impl_->owner;
    if (!origin) return false;
    // The caller found no retained root. Check only for invalidation after the
    // provider returned. Never take a value from a later view.
    std::lock_guard<std::mutex> lock(origin->mutex);
    if (origin->data == impl_->data) return false;
    const auto it = origin->data->rings.find(catalog);
    return origin->epochs != impl_->epochs ||
           (it != origin->data->rings.end() && it->second->raw_view && !it->second->values.empty());
}

std::unique_ptr<StepHistorySource> StepHistory::copy() const { return clone(); }
std::unique_ptr<StepHistory> StepHistory::clone() const { return clone(instrument()); }

std::string StepHistory::instrument() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->data->parts->front().key;
}

std::unique_ptr<StepHistory> StepHistory::clone(const std::string& instrument) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->refresh_cursor_scope();
    auto copy = std::make_unique<StepHistory>(impl_->budget_bytes);
    const Impl& src = *impl_;
    Impl& dst = *copy->impl_;
    // A clone has an independent lock. Only views share rings with the owner.
    for (const auto& [key, ring] : src.data->rings) dst.data->rings.emplace(key, *ring);
    auto& parts = dst.data->parts.edit();
    parts = *src.data->parts;
    for (Impl::Part& part : parts) {
        part.values.reset();
        part.scope.references.clear();
    }
    const auto first = std::find_if(parts.begin(), parts.end(), [&](const Impl::Part& p) { return p.key == instrument; });
    if (first != parts.end()) std::rotate(parts.begin(), first, std::next(first));
    for (const auto& [key, ring] : src.data->resources) dst.data->resources.emplace(key, *ring);
    dst.pins = src.pins;
    dst.retained_pins = src.retained_pins;
    dst.project_depths = src.project_depths;
    dst.resource_bytes = src.resource_bytes;
    dst.resource_serial = src.resource_serial;
    dst.run = src.run;
    dst.epochs = src.epochs;
    dst.cursor = src.cursor;
    dst.blueprint_speed = src.blueprint_speed;
    dst.play = src.play;
    dst.publish_ids();
    return copy;
}

InstrumentHistory::InstrumentHistory(StepHistory& history, const std::string& key, bool edit)
    : history_(history), key_(edit ? StepHistory::Impl::edit_key(key) : key) {}

std::optional<std::pair<std::int64_t, TensorData>> InstrumentHistory::at(const std::string& source, std::int64_t step) const {
    const StepHistory::Impl& h = *history_.impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    return h.at(h.part(key_), source, step);
}

WindowRead InstrumentHistory::read_window(const std::string& source, std::int64_t lo, std::int64_t hi, std::size_t limit,
                                          const WindowPart* has) const {
    const StepHistory::Impl& h = *history_.impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    return h.read_window(h.part(key_), source, lo, hi, limit, has);
}

std::optional<ResourceVersion> InstrumentHistory::resource_at(const std::string& key, std::int64_t step) const {
    const StepHistory::Impl& h = *history_.impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    return h.resource_at(h.part(key_), key, step);
}

std::vector<ResourceVersion> InstrumentHistory::resource_versions(const std::string& key) const {
    const StepHistory::Impl& h = *history_.impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    return h.resource_versions(h.part(key_), key);
}

std::vector<KeptResource> InstrumentHistory::kept_resources() const {
    const StepHistory::Impl& h = *history_.impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    return h.kept_resources(h.part(key_));
}

std::vector<std::pair<KeptResource, ResourceVersion>> InstrumentHistory::resources_at(
    const std::map<std::string, std::string>& pins, std::int64_t step, ResourceFrames& frames) const {
    const StepHistory::Impl& h = *history_.impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    const auto& part = h.part(key_);
    std::vector<std::pair<KeptResource, ResourceVersion>> out;
    for (const auto& [key, ring] : h.data->resources) {
        const auto id = part.blueprint.program_of(ring->program);
        const auto pin = id ? pins.find(*id) : pins.end();
        if (pin == pins.end() || pin->second != ring->pin) continue;
        const auto version = ring->versions.upper_bound(step);
        if (version == ring->versions.begin()) continue;
        const std::string own = *id + key.substr(ring->program.size());
        frames.emplace(own, ring->publish());
        out.emplace_back(ring->summary(own), std::prev(version)->second);
    }
    return out;
}

std::vector<KeptSource> InstrumentHistory::kept(std::map<std::string, std::int64_t>* latest) const {
    const StepHistory::Impl& h = *history_.impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    return h.kept(h.part(key_), latest);
}

KeptSteps InstrumentHistory::kept_steps() const {
    StepHistory::Impl& h = *history_.impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    h.refresh_cursor_scope();
    return h.steps_locked(h.part(key_));
}

CursorState InstrumentHistory::cursor() const {
    StepHistory::Impl& h = *history_.impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    h.refresh_cursor_scope();
    return h.cursor_of(h.part(key_));
}

CursorSteps InstrumentHistory::cursor_steps() const {
    StepHistory::Impl& h = *history_.impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    h.refresh_cursor_scope();
    const auto& part = h.part(key_);
    return {h.cursor_of(part), h.steps_locked(part)};
}

CursorState InstrumentHistory::set_cursor(const CursorState& wanted) {
    StepHistory::Impl& h = *history_.impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    h.refresh_cursor_scope();
    return h.set_cursor(h.part(key_), wanted);
}

CursorState InstrumentHistory::step_cursor(std::int64_t count) {
    StepHistory::Impl& h = *history_.impl_;
    std::lock_guard<std::mutex> lock(h.mutex);
    h.refresh_cursor_scope();
    return h.step_cursor(h.part(key_), count);
}

}  // namespace caliper_builder
