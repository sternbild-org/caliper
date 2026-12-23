#include "protocol/caliper_codes.gen.h"
#include <core/session/shown_panel.h>

#include <core/session/chain_hooks.h>
#include <core/session/panel_snapshot.h>
#include <core/session/values.h>

#include <functional>
#include <utility>

namespace caliper_builder {

// A retained evaluation can replace the value at a held step without changing
// the source generation. Mix only the evaluation bindings this panel received.
std::uint64_t display_generation(const PanelData& panel) {
    std::uint64_t generation = panel.generation;
    std::size_t binding = 0;
    const auto mix = [&](std::uint64_t value) {
        generation ^= value + 0x9e3779b97f4a7c15ull + (generation << 6) + (generation >> 2);
    };
    const auto evaluation = [&](const auto& source) {
        ++binding;
        if (source.evaluation_id.empty() && source.parent_evaluation.empty()) return;
        mix(binding);
        mix(std::hash<std::string>{}(source.evaluation_id));
        mix(std::hash<std::string>{}(source.parent_evaluation));
    };
    for (const auto& source : panel.sources) evaluation(source);
    for (const auto& slot : panel.slots) evaluation(slot);
    for (const auto& entity : panel.entities)
        for (const auto& slot : entity.slots) evaluation(slot);
    return generation;
}

namespace {

using nlohmann::json;

bool same_source(const caliper::BoundSource& a, const caliper::BoundSource& b) {
    return a.source == b.source && a.slot == b.slot && a.state == b.state && a.step == b.step &&
           a.on_demand == b.on_demand && a.no_history == b.no_history && a.evaluation_id == b.evaluation_id &&
           a.parent_evaluation == b.parent_evaluation;
}

bool same_error(const Error& a, const Error& b) {
    return a.code == b.code && a.message == b.message && a.where == b.where;
}

bool same_shown(const ShownPanel& a, const ShownPanel& b) {
    if (a.phase() != b.phase() || a.panel() != b.panel() || a.data() != b.data() || !(a.options() == b.options()) ||
        !same_error(a.notice(), b.notice()))
        return false;
    const PanelWait* wa = a.wait();
    const PanelWait* wb = b.wait();
    return (!wa && !wb) || (wa && wb && *wa == *wb);
}

bool out_of_range(const Error& e) { return e && e.code == caliper_codes::kResolveOutOfRange; }

json pair_json(const std::array<double, 2>& p) { return json::array({p[0], p[1]}); }

bool pair_from(const json& o, const char* key, std::optional<std::array<double, 2>>* out, std::string* why) {
    const auto it = o.find(key);
    if (it == o.end() || it->is_null()) return true;
    if (!it->is_array() || it->size() != 2 || !(*it)[0].is_number() || !(*it)[1].is_number()) {
        *why = std::string("shown.options.") + key + ": not a pair of numbers";
        return false;
    }
    *out = std::array<double, 2>{(*it)[0].get<double>(), (*it)[1].get<double>()};
    return true;
}

// The source states travel in the form of the panel data (panel_snapshot.h), which has one writer
// and one reader of a bound source.
json sources_json(const std::vector<caliper::BoundSource>& sources) {
    PanelData carrier;
    carrier.sources = sources;
    return panel_snapshot_json(carrier)["sources"];
}

bool sources_from(const json& value, std::vector<caliper::BoundSource>* out, std::string* why) {
    PanelData carrier;
    json form = panel_snapshot_json(carrier);
    form["sources"] = value;
    PanelSnapshotDecode decoded = panel_from_snapshot_json(form);
    if (!decoded.ok()) {
        *why = "shown.wait: " + decoded.why;
        return false;
    }
    *out = std::move(decoded.data.sources);
    return true;
}

}  // namespace

bool operator==(const PanelWait& a, const PanelWait& b) {
    if (a.loader_busy != b.loader_busy || a.sources.size() != b.sources.size()) return false;
    for (std::size_t i = 0; i < a.sources.size(); ++i)
        if (!same_source(a.sources[i], b.sources[i])) return false;
    return true;
}

bool operator==(const PanelOptionValues& a, const PanelOptionValues& b) {
    return a.colormap == b.colormap && a.range == b.range && a.x_range == b.x_range && a.y_range == b.y_range;
}

PanelOptionValues panel_option_values(const blueprint::Panel& panel, const ChainContext* chain) {
    PanelOptionValues out;
    for (const auto& [key, ref] : panel.options.references) {
        json v = chain && chain->values ? chain->values->value(ref) : ref.fallback;
        if (v.is_null()) v = ref.fallback;
        if (key == "colormap") {
            if (v.is_string()) out.colormap = v.get<std::string>();
            continue;
        }
        if (!v.is_array() || v.size() != 2 || !v[0].is_number() || !v[1].is_number()) continue;
        const std::array<double, 2> pair{v[0].get<double>(), v[1].get<double>()};
        if (key == "range") out.range = pair;
        else if (key == "x_range") out.x_range = pair;
        else if (key == "y_range") out.y_range = pair;
    }
    return out;
}

blueprint::Panel panel_with_options(const blueprint::Panel& panel, const PanelOptionValues& values) {
    blueprint::Panel out = panel;
    if (values.colormap) out.options.colormap = values.colormap;
    if (values.range) out.options.range = values.range;
    if (values.x_range) out.options.x_range = values.x_range;
    if (values.y_range) out.options.y_range = values.y_range;
    return out;
}

ShownPanel ShownPanel::loading(std::string panel, PanelWait wait) {
    ShownPanel out;
    out.panel_ = std::move(panel);
    out.wait_ = std::move(wait);
    return out;
}

ShownPanel ShownPanel::settled(std::shared_ptr<const PanelData> data, PanelOptionValues options, Error notice) {
    ShownPanel out;
    if (!data) return out;
    out.phase_ = Phase::settled;
    out.panel_ = data->panel;
    out.data_ = std::move(data);
    out.options_ = std::move(options);
    out.notice_ = std::move(notice);
    return out;
}

ShownPanel ShownPanel::held(std::shared_ptr<const PanelData> data, PanelOptionValues options, Error notice,
                            PanelWait wait) {
    ShownPanel out = settled(std::move(data), std::move(options), std::move(notice));
    if (!out.data_) return out;
    out.phase_ = Phase::held;
    out.wait_ = std::move(wait);
    return out;
}

const char* to_string(ShownPanel::Phase phase) {
    switch (phase) {
        case ShownPanel::Phase::loading: return "loading";
        case ShownPanel::Phase::settled: return "settled";
        case ShownPanel::Phase::held: return "held";
    }
    return "loading";
}

bool shown_phase_from_string(std::string_view text, ShownPanel::Phase& out) {
    if (text == "loading") out = ShownPanel::Phase::loading;
    else if (text == "settled") out = ShownPanel::Phase::settled;
    else if (text == "held") out = ShownPanel::Phase::held;
    else return false;
    return true;
}

bool advance_panel(PanelTrack& track, std::shared_ptr<const PanelData> resolved, PanelOptionValues options) {
    if (!resolved) return false;
    if (track.shown && track.resolved == resolved && track.shown->options() == options) return false;
    track.resolved = resolved;
    const ShownPanel* before = track.shown.get();
    const bool has_frame = before && before->phase() != ShownPanel::Phase::loading;
    ShownPanel next;
    if (resolved->error.code == caliper_codes::kResolveBusy) {
        PanelWait wait;
        wait.loader_busy = true;
        next = has_frame ? ShownPanel::held(before->data(), before->options(), before->notice(), std::move(wait))
                         : ShownPanel::loading(resolved->panel, std::move(wait));
    } else {
        const caliper::SourceGate gate = caliper::source_gate(resolved->sources);
        if (!gate.complete() && !gate.unavailable && track.last_good && has_frame) {
            next = ShownPanel::held(before->data(), before->options(), before->notice(), PanelWait{resolved->sources, false});
        } else if (!gate.complete() && !gate.unavailable) {
            next = ShownPanel::loading(resolved->panel, PanelWait{resolved->sources, false});
        } else if (!gate.complete()) {
            // A source that no run supplies is an answer. The resolve is the explicit state, and the
            // last complete data stays for the time when the source comes back.
            next = ShownPanel::settled(resolved, std::move(options));
        } else {
            std::shared_ptr<const PanelData> data = resolved;
            Error notice;
            if (out_of_range(resolved->error)) {
                notice = resolved->error;
                if (track.last_good) {
                    auto kept = std::make_shared<PanelData>(*track.last_good);
                    kept->generation = resolved->generation;
                    data = std::move(kept);
                }
            } else if (!resolved->error) {
                std::shared_ptr<PanelData> merged;
                for (std::size_t i = 0; i < resolved->entities.size(); ++i) {
                    const EntityData& ent = resolved->entities[i];
                    if (!out_of_range(ent.error)) continue;
                    if (!notice) notice = ent.error;
                    if (!track.last_good) continue;
                    for (const EntityData& old : track.last_good->entities)
                        if (old.path == ent.path && !old.error) {
                            if (!merged) merged = std::make_shared<PanelData>(*resolved);
                            merged->entities[i] = old;
                            break;
                        }
                }
                if (merged) data = std::move(merged);
            }
            if (!data->error) track.last_good = data;
            next = ShownPanel::settled(std::move(data), std::move(options), std::move(notice));
        }
    }
    if (before && same_shown(*before, next)) return false;
    track.shown = std::make_shared<const ShownPanel>(std::move(next));
    return true;
}

json shown_panel_json(const ShownPanel& shown, const std::vector<std::shared_ptr<const PanelData>>& panels) {
    json o = {{"panel", shown.panel()}, {"phase", to_string(shown.phase())}};
    if (shown.data()) {
        std::size_t at = 0;
        while (at < panels.size() && panels[at] != shown.data()) ++at;
        if (at < panels.size()) o["data"] = at;
        else o["own"] = panel_snapshot_json(*shown.data());
        json options = json::object();
        const PanelOptionValues& v = shown.options();
        if (v.colormap) options["colormap"] = *v.colormap;
        if (v.range) options["range"] = pair_json(*v.range);
        if (v.x_range) options["x_range"] = pair_json(*v.x_range);
        if (v.y_range) options["y_range"] = pair_json(*v.y_range);
        if (!options.empty()) o["options"] = std::move(options);
        if (const Error& n = shown.notice())
            o["notice"] = {{"code", n.code}, {"message", n.message}, {"where", n.where}};
    }
    if (const PanelWait* wait = shown.wait())
        o["wait"] = {{"sources", sources_json(wait->sources)}, {"loader_busy", wait->loader_busy}};
    return o;
}

bool shown_panel_from_json(const json& value, const std::vector<std::shared_ptr<const PanelData>>& panels,
                           ShownPanel* out, std::string* why) {
    const auto fail = [why](std::string text) {
        *why = std::move(text);
        return false;
    };
    if (!value.is_object()) return fail("shown: not an object");
    const auto panel = value.find("panel");
    const auto phase_text = value.find("phase");
    if (panel == value.end() || !panel->is_string()) return fail("shown.panel: not a string");
    ShownPanel::Phase phase = ShownPanel::Phase::loading;
    if (phase_text == value.end() || !phase_text->is_string() ||
        !shown_phase_from_string(phase_text->get<std::string>(), phase))
        return fail("shown.phase: not loading, settled or held");

    PanelWait wait;
    if (const auto w = value.find("wait"); w != value.end() && !w->is_null()) {
        if (!w->is_object()) return fail("shown.wait: not an object");
        const auto sources = w->find("sources");
        const auto busy = w->find("loader_busy");
        if (sources == w->end() || !sources->is_array()) return fail("shown.wait.sources: not an array");
        if (busy == w->end() || !busy->is_boolean()) return fail("shown.wait.loader_busy: not a boolean");
        if (!sources_from(*sources, &wait.sources, why)) return false;
        wait.loader_busy = busy->get<bool>();
    } else if (phase != ShownPanel::Phase::settled) {
        return fail("shown.wait: missing");
    }
    if (phase == ShownPanel::Phase::loading) {
        *out = ShownPanel::loading(panel->get<std::string>(), std::move(wait));
        return true;
    }

    std::shared_ptr<const PanelData> data;
    if (const auto at = value.find("data"); at != value.end() && !at->is_null()) {
        if (!at->is_number_unsigned() || at->get<std::size_t>() >= panels.size())
            return fail("shown.data: not the index of a panel");
        data = panels[at->get<std::size_t>()];
    } else if (const auto own = value.find("own"); own != value.end() && !own->is_null()) {
        PanelSnapshotDecode decoded = panel_from_snapshot_json(*own);
        if (!decoded.ok()) return fail("shown.own: " + decoded.why);
        data = std::make_shared<const PanelData>(std::move(decoded.data));
    }
    if (!data) return fail("shown.data: missing");
    if (data->panel != panel->get<std::string>()) return fail("shown.data: the data of another panel");

    PanelOptionValues options;
    if (const auto o = value.find("options"); o != value.end() && !o->is_null()) {
        if (!o->is_object()) return fail("shown.options: not an object");
        if (const auto c = o->find("colormap"); c != o->end() && !c->is_null()) {
            if (!c->is_string()) return fail("shown.options.colormap: not a string");
            options.colormap = c->get<std::string>();
        }
        if (!pair_from(*o, "range", &options.range, why) || !pair_from(*o, "x_range", &options.x_range, why) ||
            !pair_from(*o, "y_range", &options.y_range, why))
            return false;
    }
    Error notice;
    if (const auto n = value.find("notice"); n != value.end() && !n->is_null()) {
        if (!n->is_object() || !n->contains("code") || !(*n)["code"].is_string() || !n->contains("message") ||
            !(*n)["message"].is_string() || !n->contains("where") || !(*n)["where"].is_string())
            return fail("shown.notice: not an error");
        notice = Error((*n)["code"].get<std::string>(), (*n)["message"].get<std::string>(),
                       (*n)["where"].get<std::string>());
    }
    *out = phase == ShownPanel::Phase::settled
        ? ShownPanel::settled(std::move(data), std::move(options), std::move(notice))
        : ShownPanel::held(std::move(data), std::move(options), std::move(notice), std::move(wait));
    return true;
}

}  // namespace caliper_builder
