// The snapshot of the session for the browser's instrument page (page_snapshot.h).
#include <core/session/page_snapshot.h>
#include <core/command_keys.gen.h>
#include <algorithm>

#include <core/blueprint/blueprint.h>
#include <core/session/panel_snapshot.h>

#include "core/session/snapshot_reader.h"

#include <array>
#include <cstring>
#include <utility>

namespace caliper_builder {

using nlohmann::json;

namespace {

using snapshot_internal::Reader;

json error_json(const Error& e) {
    return {
        {cmd::Diagnostic::kCode, e.code}, {cmd::Diagnostic::kMessage, e.message}, {cmd::Diagnostic::kWhere, e.where}};
}

json cursor_json_of(const CursorState& c) {
    return {{"step", c.step}, {"first", c.first}, {"latest", c.latest},
            {"live", c.live}, {"playing", c.playing}, {"speed", c.speed}};
}

json version_json(const ResourceVersion& v) {
    json o = {{"step", v.step},     {"count", v.count}, {"stride", v.stride}, {"width", v.width},
              {"height", v.height}, {"format", v.format}, {"serial", v.serial}};
    if (v.elements) o["elements"] = *v.elements;
    o["base64"] = v.bytes ? snapshot_base64(v.bytes->data(), v.bytes->size()) : std::string();
    return o;
}

json resource_json(const SnapshotResource& r) {
    json fields = json::array();
    for (const ResourceField& f : r.kept.fields) fields.push_back({{"name", f.name}, {"type", f.type}, {"offset", f.offset}});
    json o = {{"key", r.kept.key},       {"first", r.kept.first},   {"last", r.kept.last},
              {"versions", r.kept.versions}, {"keep", r.kept.keep}, {"stride", r.kept.stride},
              {"bytes", r.kept.bytes},   {"fields", std::move(fields)}};
    if (r.at) o["at"] = version_json(*r.at);
    return o;
}

// The kept steps as runs of [first, stride, count]: steps kept at an even stride take one run.
json step_runs(const KeptSteps& steps) {
    json runs = json::array();
    std::size_t i = 0;
    while (i < steps.size()) {
        std::size_t n = 1;
        std::int64_t stride = 0;
        if (i + 1 < steps.size()) {
            stride = steps[i + 1] - steps[i];
            n = 2;
            while (i + n < steps.size() && steps[i + n] - steps[i + n - 1] == stride) ++n;
        }
        runs.push_back({steps[i], stride, n});
        i += n;
    }
    return runs;
}

// The browser page knows a run that starts from the load state, thus awaiting_attachment stays in the app.
json readout_json(const RunReadout& readout, PageAudience audience) {
    json o = {{"state", readout.state}};
    if (readout.step) o["step"] = *readout.step;
    if (readout.rate) o["rate"] = *readout.rate;
    if (audience == PageAudience::viewer) return o;
    const auto put = [&o](const char* key, const std::optional<RunSample>& sample) {
        if (!sample) return;
        o[key] = {{"value", sample->value}};
        if (sample->step) o[key]["step"] = *sample->step;
    };
    put("accuracy", readout.accuracy);
    put("loss", readout.loss);
    return o;
}

bool readout_from(Reader& r, const json& o, const std::string& path, RunReadout* readout) {
    if (!o.is_object()) return r.fail(path, snapshot_internal::kNotObject);
    const auto sample = [&](const char* key, std::optional<RunSample>* out) {
        if (!o.contains(key)) return true;
        const json* value = r.object(o, key, path);
        RunSample read{};
        if (!value || !r.number(*value, "value", path + "." + key, &read.value) ||
            !r.optional_integer(*value, "step", path + "." + key, &read.step)) return false;
        *out = read;
        return true;
    };
    if (o.contains("rate") && !r.number(o, "rate", path, &readout->rate.emplace())) return false;
    return r.str(o, "state", path, &readout->state) && r.optional_integer(o, "step", path, &readout->step) &&
           sample("accuracy", &readout->accuracy) && sample("loss", &readout->loss);
}

json frame_json(const PageFrame& f, PageAudience audience) {
    json panels = json::array();
    for (const auto& p : f.panels) {
        if (!p) {
            panels.push_back(nullptr);
            continue;
        }
        const auto audio = f.audio_sources.find(p->panel);
        panels.push_back(audio == f.audio_sources.end() ? panel_snapshot_json(*p)
                                                        : panel_snapshot_json(*p, audio->second));
    }
    json states = json::object();
    for (const auto& [id, v] : f.states) states[id] = v;
    json controls = json::object();
    for (const auto& [id, v] : f.controls) controls[id] = v;
    json picks = json::object();
    for (const auto& [panel, pick] : f.picks) picks[panel] = pick_snapshot_json(pick);
    json resources = json::array();
    for (const SnapshotResource& r : f.resources) resources.push_back(resource_json(r));
    json kept = json::array();
    for (const SnapshotKeptValue& k : f.kept_values)
        if (k.value.sample_rate_hz() == 0)
            kept.push_back({{"source", k.source}, {"step", k.step}, {"tensor", tensor_snapshot_json(k.value)}});
    json notices = json::object();
    for (const auto& [panel, n] : f.notices) {
        json o = error_json(n.error);
        o["command"] = n.command;
        notices[panel] = std::move(o);
    }
    json o = {{"catalog_revision", f.catalog_revision},
              {"panels", std::move(panels)},
              {"states", std::move(states)},
              {"controls", std::move(controls)},
              {"picks", std::move(picks)},
              {"run", f.run},
              {"cursor", cursor_json_of(f.cursor)},
              {"kept_steps", step_runs(f.kept_steps)},
              {"resources", std::move(resources)},
              {"kept_values", std::move(kept)},
              {"run_state", f.run_state ? run_state_snapshot_json(*f.run_state, audience) : json()},
              {"progress", f.progress},
              {"load", {{"state", f.load_state},
                        {"reason", f.load_reason},
                        {"shaders", f.load_shaders ? json::array({f.load_shaders->done, f.load_shaders->total}) : json()}}},
              {"notices", std::move(notices)},
              {"program_entities", json::object()}};
    for (const auto& [scene, paths] : f.program_entities) o["program_entities"][scene] = paths;
    if (!f.shown.empty()) {
        json shown = json::array();
        for (const auto& s : f.shown)
            if (s) shown.push_back(shown_panel_json(*s, f.panels));
        o["shown"] = std::move(shown);
    }
    if (f.readout) o["readout"] = readout_json(*f.readout, audience);
    if (!f.workspace_generation.empty()) o["workspace_generation"] = f.workspace_generation;
    if (audience == PageAudience::person && !f.run_attachment.empty()) o["run_attachment"] = f.run_attachment;
    if (audience == PageAudience::person)
        for (const auto& [panel, late] : f.late) {
            const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - late.arrived);
            o["late"][panel] = {{"step", late.step}, {"age_ms", std::max<std::int64_t>(0, age.count())}};
        }
    if (audience == PageAudience::person && f.app_evaluates) o["app_evaluates"] = true;
    if (f.page_step) o["page_step"] = *f.page_step;
    else if (f.page_live) o["page_step"] = nullptr;
    return o;
}

bool cursor_from(Reader& r, const json& o, const std::string& path, CursorState* c) {
    if (!o.is_object()) return r.fail(path, snapshot_internal::kNotObject);
    return r.integer(o, "step", path, &c->step) && r.integer(o, "first", path, &c->first) &&
           r.integer(o, "latest", path, &c->latest) && r.boolean(o, "live", path, &c->live) &&
           r.boolean(o, "playing", path, &c->playing) && r.number(o, "speed", path, &c->speed);
}

bool version_from(Reader& r, const json& o, const std::string& path, ResourceVersion* v) {
    if (!o.is_object()) return r.fail(path, snapshot_internal::kNotObject);
    std::string b64;
    if (!r.integer(o, "step", path, &v->step) || !r.integer(o, "count", path, &v->count) ||
        !r.integer(o, "stride", path, &v->stride) || !r.integer(o, "width", path, &v->width) ||
        !r.integer(o, "height", path, &v->height) || !r.str(o, "format", path, &v->format) ||
        !r.integer(o, "serial", path, &v->serial) || !r.optional_integer(o, "elements", path, &v->elements) ||
        !r.str(o, "base64", path, &b64))
        return false;
    auto bytes = std::make_shared<std::vector<std::uint8_t>>();
    if (!snapshot_unbase64(b64, bytes.get())) return r.fail(path + ".base64", snapshot_internal::kInvalidBase64);
    v->bytes = std::move(bytes);
    return true;
}

bool frame_from(Reader& r, const json& o, const std::string& path, PageFrame* f) {
    if (!o.is_object()) return r.fail(path, snapshot_internal::kNotObject);
    if (!r.integer(o, "catalog_revision", path, &f->catalog_revision) || !r.str(o, "run", path, &f->run) ||
        !r.optional_str(o, "workspace_generation", path, &f->workspace_generation) ||
        !r.optional_str(o, "run_attachment", path, &f->run_attachment)) return false;
    const json* panels = r.array(o, "panels", path);
    if (!panels) return false;
    for (std::size_t i = 0; i < panels->size(); ++i) {
        PanelSnapshotDecode d = panel_from_snapshot_json((*panels)[i]);
        if (!d.ok()) return r.fail(path + ".panels[" + std::to_string(i) + "]", d.why);
        if (!d.audio_sources.empty()) f->audio_sources.emplace(d.data.panel, std::move(d.audio_sources));
        f->panels.push_back(std::make_shared<const PanelData>(std::move(d.data)));
    }
    const json* states = r.object(o, "states", path);
    const json* controls = states ? r.object(o, "controls", path) : nullptr;
    const json* picks = controls ? r.object(o, "picks", path) : nullptr;
    if (!picks) return false;
    for (auto it = states->begin(); it != states->end(); ++it) f->states[it.key()] = it.value();
    for (auto it = controls->begin(); it != controls->end(); ++it) f->controls[it.key()] = it.value();
    for (auto it = picks->begin(); it != picks->end(); ++it) {
        PickFields p;
        std::string why;
        if (!pick_from_snapshot_json(it.value(), &p, &why)) return r.fail(path + ".picks." + it.key(), why);
        f->picks[it.key()] = std::move(p);
    }
    const json* cursor = r.field(o, "cursor", path);
    if (!cursor || !cursor_from(r, *cursor, path + ".cursor", &f->cursor)) return false;
    if (!r.optional_integer(o, "page_step", path, &f->page_step)) return false;
    const auto page_step = o.find("page_step");
    f->page_live = page_step != o.end() && page_step->is_null();
    const json* steps = r.array(o, "kept_steps", path);
    if (!steps) return false;
    // At most every step that the history can keep: each source's history and each resource's versions.
    constexpr std::uint64_t kMaxKeptSteps =
        std::uint64_t(blueprint::limits::kSources) * std::uint64_t(blueprint::limits::kHistorySteps) +
        std::uint64_t(kResourceRingsMax) * kResourceKeepMax;
    std::vector<std::int64_t> kept_steps;
    for (const json& run : *steps) {
        if (!run.is_array() || run.size() != 3 || !run[0].is_number_integer() || !run[1].is_number_integer() ||
            !run[2].is_number_unsigned())
            return r.fail(path + ".kept_steps", "a run is not [first, stride, count]");
        const std::int64_t first = run[0].get<std::int64_t>(), stride = run[1].get<std::int64_t>();
        const std::uint64_t count = run[2].get<std::uint64_t>();
        if (count == 0 || count > kMaxKeptSteps - kept_steps.size())
            return r.fail(path + ".kept_steps", "more steps than the history keeps");
        for (std::uint64_t k = 0; k < count; ++k) kept_steps.push_back(first + static_cast<std::int64_t>(k) * stride);
    }
    f->kept_steps = std::move(kept_steps);
    const json* resources = r.array(o, "resources", path);
    if (!resources) return false;
    for (std::size_t i = 0; i < resources->size(); ++i) {
        const std::string rp = path + ".resources[" + std::to_string(i) + "]";
        const json& x = (*resources)[i];
        SnapshotResource res;
        if (!x.is_object()) return r.fail(rp, snapshot_internal::kNotObject);
        if (!r.str(x, "key", rp, &res.kept.key) || !r.integer(x, "first", rp, &res.kept.first) ||
            !r.integer(x, "last", rp, &res.kept.last) || !r.integer(x, "versions", rp, &res.kept.versions) ||
            !r.integer(x, "keep", rp, &res.kept.keep) || !r.integer(x, "stride", rp, &res.kept.stride) ||
            !r.integer(x, "bytes", rp, &res.kept.bytes))
            return false;
        const json* fields = r.array(x, "fields", rp);
        if (!fields) return false;
        for (std::size_t k = 0; k < fields->size(); ++k) {
            const std::string fp = rp + ".fields[" + std::to_string(k) + "]";
            ResourceField rf;
            if (!(*fields)[k].is_object()) return r.fail(fp, snapshot_internal::kNotObject);
            if (!r.str((*fields)[k], "name", fp, &rf.name) || !r.str((*fields)[k], "type", fp, &rf.type) ||
                !r.integer((*fields)[k], "offset", fp, &rf.offset))
                return false;
            res.kept.fields.push_back(std::move(rf));
        }
        if (const auto at = x.find("at"); at != x.end() && !at->is_null()) {
            ResourceVersion v;
            if (!version_from(r, *at, rp + ".at", &v)) return false;
            res.at = std::move(v);
        }
        f->resources.push_back(std::move(res));
    }
    const json* kept = r.array(o, "kept_values", path);
    if (!kept) return false;
    for (std::size_t i = 0; i < kept->size(); ++i) {
        const std::string kp = path + ".kept_values[" + std::to_string(i) + "]";
        SnapshotKeptValue k;
        if (!(*kept)[i].is_object()) return r.fail(kp, snapshot_internal::kNotObject);
        if (!r.str((*kept)[i], "source", kp, &k.source) || !r.integer((*kept)[i], "step", kp, &k.step) ||
            !r.tensor((*kept)[i], "tensor", kp, &k.value))
            return false;
        f->kept_values.push_back(std::move(k));
    }
    const json* run_state = r.field(o, "run_state", path);
    if (!run_state) return false;
    if (!run_state->is_null()) {
        RunState s;
        std::string why;
        if (!run_state_from_snapshot_json(*run_state, &s, &why)) return r.fail(path + ".run_state", why);
        f->run_state = std::move(s);
    }
    const json* progress = r.field(o, "progress", path);
    if (!progress) return false;
    f->progress = *progress;
    const json* load = r.object(o, "load", path);
    if (!load || !r.str(*load, "state", path + ".load", &f->load_state)) return false;
    // A frame of an earlier app has no reason.
    if (load->contains("reason") && !r.str(*load, "reason", path + ".load", &f->load_reason)) return false;
    const json* shaders = r.field(*load, "shaders", path + ".load");
    if (!shaders) return false;
    if (!shaders->is_null()) {
        if (!shaders->is_array() || shaders->size() != 2 || !(*shaders)[0].is_number_integer() ||
            !(*shaders)[1].is_number_integer())
            return r.fail(path + ".load.shaders", "not a pair of integers");
        f->load_shaders = caliper::LoadUnits{(*shaders)[0].get<std::int64_t>(), (*shaders)[1].get<std::int64_t>()};
    }
    if (const auto readout = o.find("readout"); readout != o.end() && !readout->is_null()) {
        if (!readout_from(r, *readout, path + ".readout", &f->readout.emplace())) return false;
    }
    if (const auto shown = o.find("shown"); shown != o.end() && !shown->is_null()) {
        if (!shown->is_array()) return r.fail(path + ".shown", snapshot_internal::kNotArray);
        for (std::size_t i = 0; i < shown->size(); ++i) {
            ShownPanel panel;
            std::string why;
            if (!shown_panel_from_json((*shown)[i], f->panels, &panel, &why))
                return r.fail(path + ".shown[" + std::to_string(i) + "]", why);
            f->shown.push_back(std::make_shared<const ShownPanel>(std::move(panel)));
        }
    }
    const json* notices = r.object(o, "notices", path);
    if (!notices) return false;
    for (auto it = notices->begin(); it != notices->end(); ++it) {
        const std::string np = path + ".notices." + it.key();
        SnapshotNotice n;
        if (!it->is_object()) return r.fail(np, snapshot_internal::kNotObject);
        if (!r.str(*it, "command", np, &n.command) || !r.str(*it, "code", np, &n.error.code) ||
            !r.str(*it, "message", np, &n.error.message) || !r.str(*it, "where", np, &n.error.where))
            return false;
        f->notices[it.key()] = std::move(n);
    }
    if (const auto late = o.find("late"); late != o.end()) {
        if (!late->is_object()) return r.fail(path + ".late", snapshot_internal::kNotObject);
        for (const auto& [panel, entry] : late->items()) {
            const std::string lp = path + ".late." + panel;
            std::int64_t age = 0;
            if (!entry.is_object()) return r.fail(lp, snapshot_internal::kNotObject);
            if (!r.integer(entry, "step", lp, &f->late[panel].step) || !r.integer(entry, "age_ms", lp, &age)) return false;
            f->late[panel].arrived = std::chrono::steady_clock::now() - std::chrono::milliseconds(age);
        }
    }
    if (o.contains("app_evaluates") && !r.boolean(o, "app_evaluates", path, &f->app_evaluates)) return false;
    const json* scenes = r.object(o, "program_entities", path);
    if (!scenes) return false;
    for (const auto& [scene, paths] : scenes->items()) {
        const std::string sp = path + ".program_entities." + scene;
        if (!paths.is_object()) return r.fail(sp, snapshot_internal::kNotObject);
        for (const auto& [entity, own] : paths.items())
            if (!r.str(paths, entity.c_str(), sp, &f->program_entities[scene][entity])) return false;
    }
    return true;
}

}  // namespace

const ShownPanel* shown_panel(const PageFrame& frame, std::string_view panel) {
    for (const auto& s : frame.shown)
        if (s && s->panel() == panel) return s.get();
    return nullptr;
}

bool PageFrame::waiting_for_sources(const std::vector<std::string>& visible) const {
    for (const auto& panel : shown)
        if (panel && panel->phase() == ShownPanel::Phase::loading &&
            std::find(visible.begin(), visible.end(), panel->panel()) != visible.end())
            return true;
    return false;
}

json pick_snapshot_json(const PickFields& p) {
    json o = {{"entity", p.entity}};
    auto put = [&o](const char* key, const auto& v) {
        if (v) o[key] = *v;
    };
    put("index", p.index);
    put("row_id", p.row_id);
    put("row", p.row);
    put("column", p.column);
    if (p.position) o["position"] = {(*p.position)[0], (*p.position)[1], (*p.position)[2]};
    put("value", p.value);
    put("step", p.step);
    put("annotation", p.annotation);
    put("program", p.program);
    put("item", p.item);
    json fields = json::array();
    for (const auto& [name, value] : p.program_fields) fields.push_back({name, value});
    o["program_fields"] = std::move(fields);
    if (p.tensor_index)
        o["tensor_index"] = {(*p.tensor_index)[0], (*p.tensor_index)[1], (*p.tensor_index)[2], (*p.tensor_index)[3]};
    return o;
}

bool pick_from_snapshot_json(const json& o, PickFields* p, std::string* why) {
    Reader r;
    const std::string path = "pick";
    auto optional_number = [&](const char* key, std::optional<double>* out) {
        const auto it = o.find(key);
        if (it == o.end() || it->is_null()) return true;
        if (!it->is_number()) return r.fail(path + "." + key, snapshot_internal::kNotNumber);
        *out = it->get<double>();
        return true;
    };
    auto optional_string = [&](const char* key, std::optional<std::string>* out) {
        const auto it = o.find(key);
        if (it == o.end() || it->is_null()) return true;
        if (!it->is_string()) return r.fail(path + "." + key, snapshot_internal::kNotString);
        *out = it->get<std::string>();
        return true;
    };
    if (!o.is_object()) r.fail(path, snapshot_internal::kNotObject);
    else if (r.str(o, "entity", path, &p->entity) && r.optional_integer(o, "index", path, &p->index) &&
             r.optional_integer(o, "row_id", path, &p->row_id) && r.optional_integer(o, "row", path, &p->row) &&
             r.optional_integer(o, "column", path, &p->column) && optional_number("value", &p->value) &&
             r.optional_integer(o, "step", path, &p->step) && optional_string("annotation", &p->annotation) &&
             optional_string("program", &p->program) && r.optional_integer(o, "item", path, &p->item)) {
        if (const auto pos = o.find("position"); pos != o.end() && !pos->is_null()) {
            if (!pos->is_array() || pos->size() != 3 || !(*pos)[0].is_number() || !(*pos)[1].is_number() ||
                !(*pos)[2].is_number())
                r.fail(path + ".position", "not three numbers");
            else
                p->position = std::array<double, 3>{(*pos)[0].get<double>(), (*pos)[1].get<double>(), (*pos)[2].get<double>()};
        }
        if (const json* fields = r.why.empty() ? r.array(o, "program_fields", path) : nullptr)
            for (const json& f : *fields) {
                if (!f.is_array() || f.size() != 2 || !f[0].is_string() || !f[1].is_number()) {
                    r.fail(path + ".program_fields", "not a list of [name, number]");
                    break;
                }
                p->program_fields.emplace_back(f[0].get<std::string>(), f[1].get<double>());
            }
        if (const auto ti = o.find("tensor_index"); r.why.empty() && ti != o.end() && !ti->is_null()) {
            if (!ti->is_array() || ti->size() != 4) r.fail(path + ".tensor_index", "not four integers");
            else {
                std::array<std::int64_t, 4> idx{};
                for (std::size_t i = 0; i < 4 && r.why.empty(); ++i) {
                    if (!(*ti)[i].is_number_integer()) r.fail(path + ".tensor_index", "not four integers");
                    else idx[i] = (*ti)[i].get<std::int64_t>();
                }
                p->tensor_index = idx;
            }
        }
    }
    *why = r.why;
    return r.why.empty();
}

json run_state_snapshot_json(const RunState& s, PageAudience audience) {
    json params = json::array();
    for (const RunParam& p : s.params) {
        json o = {{"name", p.name},   {"type", p.type}, {"value", p.value}, {"pending", p.pending},
                  {"log", p.log},     {"choices", p.choices}, {"help", p.help}};
        if (p.min) o["min"] = *p.min;
        if (p.max) o["max"] = *p.max;
        params.push_back(std::move(o));
    }
    json actions = json::array();
    for (const RunAction& a : s.actions)
        actions.push_back({{"name", a.name}, {"help", a.help}, {"running", a.running}, {"queued", a.queued}});
    json o = {{"attached", s.attached}, {"control", s.control}, {"state", s.state},
              {"params", std::move(params)}, {"actions", std::move(actions)}};
    if (s.step) o["step"] = *s.step;
    if (s.steps_left) o["steps_left"] = *s.steps_left;
    // Why the person cannot change the run, which a disabled control shows. The session
    // gives it to the person's windows only (session_page_snapshot.cpp).
    if (audience == PageAudience::person && !s.why_not.empty()) o["why_not"] = s.why_not;
    return o;
}

bool run_state_from_snapshot_json(const json& o, RunState* s, std::string* why) {
    Reader r;
    const std::string path = "run_state";
    if (!o.is_object()) {
        r.fail(path, snapshot_internal::kNotObject);
    } else if (r.boolean(o, "attached", path, &s->attached) && r.boolean(o, "control", path, &s->control) &&
               r.str(o, "state", path, &s->state) && r.optional_integer(o, "step", path, &s->step) &&
               r.optional_integer(o, "steps_left", path, &s->steps_left) &&
               r.optional_str(o, "why_not", path, &s->why_not)) {
        if (const json* params = r.array(o, "params", path))
            for (std::size_t i = 0; i < params->size() && r.why.empty(); ++i) {
                const std::string pp = path + ".params[" + std::to_string(i) + "]";
                const json& x = (*params)[i];
                RunParam p;
                if (!x.is_object()) {
                    r.fail(pp, snapshot_internal::kNotObject);
                    break;
                }
                if (!r.str(x, "name", pp, &p.name) || !r.str(x, "type", pp, &p.type) || !r.boolean(x, "log", pp, &p.log) ||
                    !r.str(x, "help", pp, &p.help))
                    break;
                const json* value = r.field(x, "value", pp);
                const json* pending = value ? r.field(x, "pending", pp) : nullptr;
                const json* choices = pending ? r.array(x, "choices", pp) : nullptr;
                if (!choices) break;
                p.value = *value;
                p.pending = *pending;
                for (const json& c : *choices) {
                    if (!c.is_string()) {
                        r.fail(pp + ".choices", "a choice is not a string");
                        break;
                    }
                    p.choices.push_back(c.get<std::string>());
                }
                for (const char* key : {"min", "max"}) {
                    const auto it = x.find(key);
                    if (it == x.end() || it->is_null()) continue;
                    if (!it->is_number()) {
                        r.fail(pp + "." + key, snapshot_internal::kNotNumber);
                        break;
                    }
                    (std::string(key) == "min" ? p.min : p.max) = it->get<double>();
                }
                s->params.push_back(std::move(p));
            }
        if (const json* actions = r.why.empty() ? r.array(o, "actions", path) : nullptr)
            for (std::size_t i = 0; i < actions->size() && r.why.empty(); ++i) {
                const std::string ap = path + ".actions[" + std::to_string(i) + "]";
                const json& x = (*actions)[i];
                RunAction a;
                if (!x.is_object()) {
                    r.fail(ap, snapshot_internal::kNotObject);
                    break;
                }
                if (!r.str(x, "name", ap, &a.name) || !r.str(x, "help", ap, &a.help) ||
                    !r.boolean(x, "running", ap, &a.running) || !r.boolean(x, "queued", ap, &a.queued))
                    break;
                s->actions.push_back(std::move(a));
            }
    }
    *why = r.why;
    return r.why.empty();
}

json snapshot_pieces_json(const std::vector<SnapshotPiece>& pieces) {
    json out = json::array();
    for (const SnapshotPiece& p : pieces) {
        json files = json::object();
        for (const auto& [name, text] : p.files) files[name] = text;
        json piece = {{cmd::PageSnapshotResult::kName, p.name},
                      {cmd::PageSnapshotResult::kVersion, p.version},
                      {cmd::PageSnapshotResult::kManifest, p.manifest},
                      {cmd::PageSnapshotResult::kFiles, std::move(files)}};
        if (p.error) piece[cmd::PageSnapshotResult::kError] = error_json(p.error);
        out.push_back(std::move(piece));
    }
    return out;
}

namespace {

json tabs_json(const std::vector<PageTab>& tabs) {
    json out = json::array();
    for (const PageTab& tab : tabs) {
        json o = {{"id", tab.id}, {"name", tab.name}};
        if (!tab.opens()) o["refusal"] = tab.refusal;
        if (tab.original) o["original"] = true;
        if (tab.unsaved) o["unsaved"] = true;
        if (tab.unread) o["unread"] = true;
        if (!tab.loss.empty()) o["loss"] = tab.loss;
        out.push_back(std::move(o));
    }
    return out;
}

bool tabs_from(Reader& r, const json& value, const std::string& path, std::vector<PageTab>* out) {
    if (!value.is_array()) return r.fail(path, snapshot_internal::kNotArray);
    for (std::size_t i = 0; i < value.size(); ++i) {
        const std::string tp = path + "[" + std::to_string(i) + "]";
        const json& x = value[i];
        PageTab tab;
        if (!x.is_object()) return r.fail(tp, snapshot_internal::kNotObject);
        if (!r.str(x, "id", tp, &tab.id) || !r.str(x, "name", tp, &tab.name)) return false;
        if ((x.contains("refusal") && !r.str(x, "refusal", tp, &tab.refusal)) ||
            (x.contains("original") && !r.boolean(x, "original", tp, &tab.original)) ||
            (x.contains("unsaved") && !r.boolean(x, "unsaved", tp, &tab.unsaved)) ||
            (x.contains("unread") && !r.boolean(x, "unread", tp, &tab.unread)) ||
            (x.contains("loss") && !r.str(x, "loss", tp, &tab.loss)))
            return false;
        out->push_back(std::move(tab));
    }
    return true;
}

// The names of StatusTone, in its order.
constexpr std::array<const char*, 9> kStatusTones = {"off", "idle", "starting", "ready", "working", "active", "asking", "warning",
                                                     "error"};
static_assert(kStatusTones.size() == static_cast<std::size_t>(StatusTone::error) + 1);

constexpr std::array<const char*, 4> kSaveStates = {cmd::PageSave::kStateWaiting, cmd::PageSave::kStateAsking,
                                                    cmd::PageSave::kStateSaving,
                                                    cmd::PageSave::kStateNaming}; // of SaveQuestion::State

json save_json(const SaveQuestion& q) {
    json o = {{"id", q.id}, {"name", q.name}, {"state", kSaveStates[static_cast<std::size_t>(q.state)]}};
    if (q.copy) o["copy"] = true;
    if (!q.error.empty()) o["error"] = q.error;
    return o;
}

bool save_from(Reader& r, const json& value, const std::string& path, std::optional<SaveQuestion>* out) {
    const auto it = value.find("save");
    if (it == value.end()) return true;
    const std::string sp = path + ".save";
    std::string state;
    SaveQuestion q;
    if (!it->is_object()) return r.fail(sp, snapshot_internal::kNotObject);
    if (!r.str(*it, "id", sp, &q.id) || !r.str(*it, "name", sp, &q.name) || !r.str(*it, "state", sp, &state) ||
        (it->contains("copy") && !r.boolean(*it, "copy", sp, &q.copy)) ||
        (it->contains("error") && !r.str(*it, "error", sp, &q.error)))
        return false;
    const auto name = std::find(kSaveStates.begin(), kSaveStates.end(), state);
    if (name == kSaveStates.end()) return r.fail(sp + ".state", "not a state");
    q.state = static_cast<SaveQuestion::State>(name - kSaveStates.begin());
    *out = std::move(q);
    return true;
}

json status_json(const PageStatus& status) {
    json o = {{"text", status.text}, {"tone", kStatusTones[static_cast<std::size_t>(status.tone)]}};
    if (!status.note.empty()) o["note"] = status.note;
    return o;
}

bool status_from(Reader& r, const json& value, const char* key, const std::string& path, PageStatus* out) {
    const auto it = value.find(key);
    if (it == value.end()) return true;
    const std::string sp = path + "." + key;
    std::string tone;
    if (!it->is_object()) return r.fail(sp, snapshot_internal::kNotObject);
    if (!r.str(*it, "text", sp, &out->text) || !r.str(*it, "tone", sp, &tone) ||
        (it->contains("note") && !r.str(*it, "note", sp, &out->note)))
        return false;
    const auto name = std::find(kStatusTones.begin(), kStatusTones.end(), tone);
    if (name == kStatusTones.end()) return r.fail(sp + ".tone", "not a tone");
    out->tone = static_cast<StatusTone>(name - kStatusTones.begin());
    return true;
}

json run_json(const PageRun& run) {
    return {{cmd::PageSnapshotResult::kScript, run.script},
            {cmd::PageSnapshotResult::kArgs, run.args},
            {cmd::PageSnapshotResult::kAgain, run.again}};
}

bool texts_from(Reader& r, const json& value, const char* key, const std::string& path, std::vector<std::string>* out) {
    const json* texts = r.array(value, key, path);
    for (std::size_t i = 0; texts && i < texts->size(); ++i) {
        if (!(*texts)[i].is_string()) return r.fail(path + "." + key + "[" + std::to_string(i) + "]", snapshot_internal::kNotString);
        out->push_back((*texts)[i].get<std::string>());
    }
    return texts != nullptr;
}

bool run_from(Reader& r, const json& value, const std::string& path, PageRun* out) {
    const auto it = value.find(cmd::PageSnapshotResult::kRun);
    if (it == value.end()) return true;
    const std::string rp = path + ".run";
    if (!it->is_object()) return r.fail(rp, snapshot_internal::kNotObject);
    return r.str(*it, cmd::PageSnapshotResult::kScript, rp, &out->script) &&
           texts_from(r, *it, cmd::PageSnapshotResult::kArgs, rp, &out->args) &&
           r.boolean(*it, cmd::PageSnapshotResult::kAgain, rp, &out->again);
}

void approvals_json(const PageApprovals& approvals, json& out) {
    json cards = json::array(), decided = json::array();
    for (const PageApprovals::Card& card : approvals.waiting) {
        json o = {{"id", card.id}, {"command", card.command}, {"who", card.text.who}, {"what", card.text.what}};
        if (!card.text.loss.empty()) o["loss"] = card.text.loss;
        if (!card.text.detail.empty()) o["detail"] = card.text.detail;
        if (!card.text.body_lines.empty()) o["body_lines"] = card.text.body_lines;
        cards.push_back(std::move(o));
    }
    for (const auto& [id, answer] : approvals.decided) {
        json o = {{"id", id}, {"ok", answer.ok}};
        if (!answer.ok) o.update({{"code", answer.error.code}, {"message", answer.error.message}});
        if (!answer.approval.empty()) o["approval"] = answer.approval;
        decided.push_back(std::move(o));
    }
    out["approvals"] = std::move(cards);
    out["decided"] = std::move(decided);
}

bool approvals_from(Reader& r, const json& value, const std::string& path, std::shared_ptr<const PageApprovals>* out) {
    if (!value.contains("approvals")) return true;
    PageApprovals approvals;
    const json* cards = r.array(value, "approvals", path);
    const json* decided = cards ? r.array(value, "decided", path) : nullptr;
    if (!decided) return false;
    for (std::size_t i = 0; i < cards->size(); ++i) {
        const std::string cp = path + ".approvals[" + std::to_string(i) + "]";
        const json& x = (*cards)[i];
        PageApprovals::Card card;
        if (!x.is_object()) return r.fail(cp, snapshot_internal::kNotObject);
        if (!r.str(x, "id", cp, &card.id) || !r.str(x, "command", cp, &card.command) ||
            !r.str(x, "who", cp, &card.text.who) || !r.str(x, "what", cp, &card.text.what) ||
            (x.contains("loss") && !r.str(x, "loss", cp, &card.text.loss)) ||
            (x.contains("detail") && !r.str(x, "detail", cp, &card.text.detail)) ||
            (x.contains("body_lines") && !texts_from(r, x, "body_lines", cp, &card.text.body_lines)))
            return false;
        approvals.waiting.push_back(std::move(card));
    }
    for (std::size_t i = 0; i < decided->size(); ++i) {
        const std::string dp = path + ".decided[" + std::to_string(i) + "]";
        const json& x = (*decided)[i];
        std::string id;
        CommandResult answer;
        if (!x.is_object()) return r.fail(dp, snapshot_internal::kNotObject);
        if (!r.str(x, "id", dp, &id) || !r.boolean(x, "ok", dp, &answer.ok) ||
            (x.contains("code") && !r.str(x, "code", dp, &answer.error.code)) ||
            (x.contains("message") && !r.str(x, "message", dp, &answer.error.message)) ||
            (x.contains("approval") && !r.str(x, "approval", dp, &answer.approval)))
            return false;
        approvals.decided.emplace(std::move(id), std::move(answer));
    }
    *out = std::make_shared<const PageApprovals>(std::move(approvals));
    return true;
}

bool stop_from(Reader& r, const json& value, const std::string& path, PageStop* out) {
    const auto it = value.find("stop");
    if (it == value.end()) return true;
    if (!it->is_object()) return r.fail(path + ".stop", snapshot_internal::kNotObject);
    return r.str(*it, "run", path + ".stop", &out->run) && r.boolean(*it, "stopping", path + ".stop", &out->stopping);
}

json ink_json(const PageInk& ink) {
    auto pixels = TensorData::allocate(DType::f32, {kInkCells, kInkCells});
    std::memcpy(pixels.tensor.mutable_data(), ink.pixels.data(), ink.pixels.size() * sizeof(float));
    json taken = json::object();
    for (const auto& [window, part] : ink.taken)
        taken[window] = {{cmd::PageSnapshotResult::kGesture, part.gesture},
                         {cmd::PageSnapshotResult::kPoints, part.points},
                         {cmd::PageSnapshotResult::kOpen, part.open}};
    return {{"panel", ink.panel}, {"pixels", tensor_snapshot_json(pixels.tensor)}, {"writable", ink.writable},
            {"updating", ink.updating}, {"missing", ink.missing}, {"connected", ink.connected}, {"taken", std::move(taken)}};
}

bool ink_from(Reader& r, const json& o, const std::string& path, PageInk* ink) {
    if (!o.is_object()) return r.fail(path, snapshot_internal::kNotObject);
    if (!r.str(o, "panel", path, &ink->panel) || !r.boolean(o, "writable", path, &ink->writable) ||
        !r.boolean(o, "updating", path, &ink->updating) || !r.boolean(o, "missing", path, &ink->missing) ||
        !r.boolean(o, "connected", path, &ink->connected))
        return false;
    TensorData pixels;
    std::string why;
    const json* tensor = r.field(o, "pixels", path);
    if (!tensor) return false;
    if (!tensor_from_snapshot_json(*tensor, &pixels, &why)) return r.fail(path + ".pixels", why);
    if (pixels.dtype() != DType::f32 || pixels.shape() != std::vector<std::int64_t>{kInkCells, kInkCells})
        return r.fail(path + ".pixels", "not the cells of a pad");
    ink->pixels.resize(pixels.numel());
    std::memcpy(ink->pixels.data(), pixels.data(), pixels.nbytes());
    if (!std::all_of(ink->pixels.begin(), ink->pixels.end(), [](float v) { return v >= 0 && v <= 1; }))
        return r.fail(path + ".pixels", "a cell is not from 0 to 1");
    const json* taken = r.object(o, "taken", path);
    if (!taken) return false;
    for (auto it = taken->begin(); it != taken->end(); ++it) {
        const std::string tp = path + ".taken." + it.key();
        auto& part = ink->taken[it.key()];
        if (!it->is_object()) return r.fail(tp, snapshot_internal::kNotObject);
        if (!r.integer(*it, cmd::PageSnapshotResult::kGesture, tp, &part.gesture) ||
            !r.integer(*it, cmd::PageSnapshotResult::kPoints, tp, &part.points) ||
            !r.boolean(*it, cmd::PageSnapshotResult::kOpen, tp, &part.open))
            return false;
    }
    return true;
}

}  // namespace

json page_snapshot_json(const PageSnapshot& s) {
    return page_snapshot_json(s, s.frame ? &*s.frame : nullptr, PageAudience::person);
}

json page_snapshot_json(const PageSnapshot& s, const PageFrame* frame, PageAudience audience) {
    json o = {{"instrument", s.instrument},
              {"displayed", s.displayed},
              {"blueprint_version", s.blueprint_version},
              {"frame_version", s.frame_version},
              {"completed", s.completed}};
    if (!s.tabs_version.empty()) o["tabs_version"] = s.tabs_version;
    if (s.project) {
        o["tabs"] = tabs_json(s.project->tabs);
        o["workspace"] = s.project->workspace;
        if (!s.project->allow_all.empty()) o["allow_all"] = s.project->allow_all;
        if (!s.project->device.empty()) o["device"] = s.project->device;
        if (!s.project->link.text.empty()) o["link"] = status_json(s.project->link);
        if (!s.project->agent.text.empty()) o["agent"] = status_json(s.project->agent);
        if (s.project->tabs_busy) o["tabs_busy"] = true;
        if (s.project->save) o["save"] = save_json(*s.project->save);
        if (!s.project->run.script.empty()) o[cmd::PageSnapshotResult::kRun] = run_json(s.project->run);
        if (const PageStop& stop = s.project->stop; !stop.run.empty()) o["stop"] = {{"run", stop.run}, {"stopping", stop.stopping}};
        if (s.approvals) approvals_json(*s.approvals, o);
    }
    if (!s.ink_version.empty()) o["ink_version"] = s.ink_version;
    if (s.ink) o["ink"] = ink_json(*s.ink);
    if (s.blueprint_text) o["blueprint"] = {{"text", *s.blueprint_text}, {"pieces", snapshot_pieces_json(s.pieces)}};
    if (frame) o["frame"] = frame_json(*frame, audience);
    return o;
}

PageSnapshotDecode page_snapshot_from_json(const json& value) {
    PageSnapshotDecode out;
    PageSnapshot& s = out.snapshot;
    Reader r;
    const std::string path = "snapshot";
    if (!value.is_object()) {
        out.why = "snapshot: not an object";
        return out;
    }
    if (r.str(value, "instrument", path, &s.instrument) && r.boolean(value, "displayed", path, &s.displayed) &&
        r.str(value, "blueprint_version", path, &s.blueprint_version) &&
        r.str(value, "frame_version", path, &s.frame_version) && r.integer(value, "completed", path, &s.completed)) {
        if (const auto b = value.find("blueprint"); b != value.end() && !b->is_null()) {
            const std::string bp = path + ".blueprint";
            std::string text;
            if (!b->is_object()) {
                r.fail(bp, snapshot_internal::kNotObject);
            } else if (r.str(*b, "text", bp, &text)) {
                s.blueprint_text = std::move(text);
                if (const json* pieces = r.array(*b, "pieces", bp))
                    for (std::size_t i = 0; i < pieces->size() && r.why.empty(); ++i) {
                        const std::string pp = bp + ".pieces[" + std::to_string(i) + "]";
                        const json& x = (*pieces)[i];
                        SnapshotPiece p;
                        if (!x.is_object()) {
                            r.fail(pp, snapshot_internal::kNotObject);
                            break;
                        }
                        if (!r.str(x, cmd::PageSnapshotResult::kName, pp, &p.name) ||
                            !r.integer(x, cmd::PageSnapshotResult::kVersion, pp, &p.version) ||
                            !r.str(x, cmd::PageSnapshotResult::kManifest, pp, &p.manifest) || !r.error(x, pp, &p.error))
                            break;
                        const json* files = r.object(x, cmd::PageSnapshotResult::kFiles, pp);
                        if (!files) break;
                        for (auto it = files->begin(); it != files->end(); ++it) {
                            if (!it->is_string()) {
                                r.fail(pp + ".files." + it.key(), snapshot_internal::kNotString);
                                break;
                            }
                            p.files[it.key()] = it->get<std::string>();
                        }
                        s.pieces.push_back(std::move(p));
                    }
            }
        }
        if (value.contains("tabs_version")) r.str(value, "tabs_version", path, &s.tabs_version);
        if (const auto t = value.find("tabs"); r.why.empty() && t != value.end()) {
            PageProject project;
            if (tabs_from(r, *t, path + ".tabs", &project.tabs) && r.str(value, "workspace", path, &project.workspace) &&
                (!value.contains("allow_all") || r.str(value, "allow_all", path, &project.allow_all)) &&
                (!value.contains("device") || r.str(value, "device", path, &project.device)) &&
                status_from(r, value, "link", path, &project.link) && status_from(r, value, "agent", path, &project.agent) &&
                (!value.contains("tabs_busy") || r.boolean(value, "tabs_busy", path, &project.tabs_busy)) &&
                save_from(r, value, path, &project.save) && run_from(r, value, path, &project.run) &&
                stop_from(r, value, path, &project.stop) && approvals_from(r, value, path, &s.approvals))
                s.project = std::make_shared<const PageProject>(std::move(project));
        }
        if (value.contains("ink_version")) r.str(value, "ink_version", path, &s.ink_version);
        if (const auto i = value.find("ink"); r.why.empty() && i != value.end()) {
            PageInk ink;
            ink.instrument = s.instrument;
            if (ink_from(r, *i, path + ".ink", &ink)) s.ink = std::make_shared<const PageInk>(std::move(ink));
        }
        if (const auto f = value.find("frame"); r.why.empty() && f != value.end() && !f->is_null()) {
            PageFrame frame;
            if (frame_from(r, *f, path + ".frame", &frame)) s.frame = std::move(frame);
        }
    }
    out.why = r.why;
    return out;
}

}  // namespace caliper_builder
