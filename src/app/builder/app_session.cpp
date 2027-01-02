#include "protocol/platform/process.h"
#include "core/command_keys.gen.h"
// The builder session in the app (app_session.h).
#include "runtime/interface_engine/luau_checks.h"
#include "app/builder/app_session.h"
#include "app/shell/stderr_line.h"
#include "protocol/caliper_codes.gen.h"
#include "protocol/env_gen.h"

#if CALIPER_WITH_BUILDER
#include "app/api/session_gateway.h"
#include "app/api/snapshot_encoder.h"
#include "app/builder/agent_settings.h"   // the words of the permissions
#include "app/builder/panel_renderer.h"

#include <core/commands/command.h>
#include <core/commands/command_table.h>
#include <core/commands/journal.h>
#include <core/commands/queue.h>
#include <core/jobs/job_control.h>
#include <core/workspace/workspace_files.h>
#include <core/session/program_host.h>
#include <core/session/session.h>
#include <core/session/frame_snapshot.h>
#include <core/session/page_snapshot.h>
#include <core/session/shown_panel.h>

#include "caliper/live_net.h"   // the ops and run states of wire protocol 3.1
#include "runtime/live/live_attach.h"     // RunLink, Controls

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <limits>
#include <fstream>
#include <future>
#include <optional>
#include <set>
#include <thread>
#endif

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <system_error>
#include <utility>

namespace caliper_host {

namespace cmd = caliper_builder::cmd;

namespace {

// `path` with the home folder written as "~", as the Activity pane shows paths.
std::string shown_path(const std::string& path) {
    const char* home = std::getenv(caliper::platform::home_variable());
    if (!home || !*home) return path;
    std::string h = home;
    while (h.size() > 1 && (h.back() == '/' || h.back() == '\\')) h.pop_back();
    if (path.compare(0, h.size(), h) != 0) return path;
    if (path.size() == h.size()) return "~";
    const char next = path[h.size()];
    if (next != '/' && next != '\\') return path;
    return "~" + path.substr(h.size());
}

}  // namespace

#if CALIPER_WITH_BUILDER

namespace cb = caliper_builder;
using nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace {

std::string base64(const std::string& in) {
    static const char* k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const uint32_t v = (uint32_t)(uint8_t)in[i] << 16 | (uint32_t)(uint8_t)in[i + 1] << 8 | (uint8_t)in[i + 2];
        out += k[v >> 18 & 63];
        out += k[v >> 12 & 63];
        out += k[v >> 6 & 63];
        out += k[v & 63];
    }
    if (i + 1 == in.size()) {
        const uint32_t v = (uint32_t)(uint8_t)in[i] << 16;
        out += k[v >> 18 & 63];
        out += k[v >> 12 & 63];
        out += "==";
    } else if (i + 2 == in.size()) {
        const uint32_t v = (uint32_t)(uint8_t)in[i] << 16 | (uint32_t)(uint8_t)in[i + 1] << 8;
        out += k[v >> 18 & 63];
        out += k[v >> 12 & 63];
        out += k[v >> 6 & 63];
        out += '=';
    }
    return out;
}

cb::CommandOutput failed(const std::string& code, const std::string& message, const std::string& where = {}) {
    return cb::CommandOutput::fail(cb::Error(code, message, where));
}

json parse_object(const std::string& text) {
    json j = json::parse(text, nullptr, false);
    return j.is_object() ? j : json();
}

}  // namespace

cb::CommandInvocation instrument_command(const char* name, const std::string& id, const caliper_api::CommandSource& source) {
    cb::CommandInvocation inv;
    inv.name = name;
    inv.args = {{"id", id}};
    // From who asked; a name that is not an origin is a program's (api), never
    // the person's.
    inv.origin = cb::command_origin_from_name(source.origin).value_or(cb::CommandOrigin::api);
    inv.agent_turn = source.agent_turn;
    inv.turn_open = source.turn_open;
    inv.group = source.group;
    inv.client = source.client;
    inv.connection = source.connection;
    return inv;
}

// What the API's gateway and its held commands reach the session through:
// null once the session closes, so a command held by the server after that
// answers command.shutdown instead of touching a closed session.
struct GatewayCore {
    std::mutex m;
    AppSession::Impl* im = nullptr;
    // page.snapshot's writer (snapshot_encoder.h): its thread starts with the first snapshot and is
    // joined when the session detaches.
    caliper_api::SnapshotEncoder encoder;
};

// ---- the app's run control ------------------------------------------------------------

namespace {

// A scalar of wire protocol 3.1 as the command table's JSON, and back.
json from_net(const caliper_net::Json& v) {
    using T = caliper_net::Json::Type;
    switch (v.type()) {
        case T::Bool: return v.as_bool();
        case T::Int: {
            int64_t i = 0;
            return v.get_i64(&i) ? json(i) : json(v.as_double());
        }
        case T::UInt: {
            uint64_t u = 0;
            return v.get_u64(&u) ? json(u) : json(v.as_double());
        }
        case T::Double: return v.as_double();
        case T::String: return v.as_string();
        default: return nullptr;
    }
}

caliper_net::Json to_net(const json& v) {
    if (v.is_boolean()) return caliper_net::Json(v.get<bool>());
    if (v.is_number_unsigned()) return caliper_net::Json(v.get<uint64_t>());
    if (v.is_number_integer()) return caliper_net::Json(v.get<int64_t>());
    if (v.is_number_float()) return caliper_net::Json(v.get<double>());
    if (v.is_string()) return caliper_net::Json(v.get<std::string>());
    return caliper_net::Json();
}

// RunControls' reasons are lower-case clauses; a command's message is a sentence.
std::string sentence(std::string why) {
    if (why.empty()) return why;
    why[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(why[0])));
    if (why.back() != '.') why += '.';
    return why;
}

// The CONTROL op of an intervention (caliper_live::kOpIntervene, which this
// file does not include because live_controls.h needs ImGui).
constexpr const char* kOpIntervene = "intervene";

// Any JSON value between the wire's Json and the command table's JSON.
json from_net_json(const caliper_net::Json& v) {
    if (v.is_null()) return json();
    json out = json::parse(v.dump(), nullptr, false);
    return out.is_discarded() ? json() : out;
}

caliper_net::Json to_net_json(const json& v) {
    const std::string text = v.dump();
    caliper_net::Json out;
    std::string err;
    if (!caliper_net::Json::parse(text.data(), text.size(), &out, &err)) return caliper_net::Json();
    return out;
}

// The CONTROLS key "interventions" of the attached script ({points, active})
// as the command table's JSON, or null when the script sent none.
json interventions_json(const caliper_live::Controls* c) {
    return c ? from_net_json(c->interventions) : json();
}

std::optional<std::int64_t> opt_int(const json& o, const char* key) {
    const auto it = o.find(key);
    if (it == o.end() || !it->is_number_integer()) return std::nullopt;
    return it->get<std::int64_t>();
}

void push_run(cb::EventSink& sink, json fields) {
    cb::Event e;
    e.kind = cb::EventKind::run;
    e.origin = "script";
    e.fields = std::move(fields);
    sink.push(std::move(e));
}

}  // namespace

cb::RunState AppRunControl::state() {
    cb::RunState st;
    if (!link_ || !link_->attached()) return st;
    st.attached = true;
    st.script = link_->script();
    const caliper_live::ControlAccess access = link_->access();
    const caliper_live::Controls* c = link_->controls();
    st.control = access.allowed && c != nullptr;
    if (!access.allowed)
        st.why_not = sentence(access.why.empty() ? "the connection takes no control" : access.why);
    else if (!c)
        st.why_not = "The script has sent no controls yet.";
    if (!c) return st;
    st.state = c->run_state;
    st.stop_pending = link_->stop_pending();
    if (c->has_step) st.step = static_cast<std::int64_t>(c->step);
    if (c->run_state == CALIPER_NET_RUN_STEPPING) st.steps_left = static_cast<std::int64_t>(c->steps_left);
    for (const caliper_live::ControlParam& p : c->params) {
        cb::RunParam r;
        r.name = p.name;
        r.type = p.type;
        r.value = from_net(p.value);
        r.pending = from_net(link_->pending_value(p));
        if (p.has_min) r.min = p.min;
        if (p.has_max) r.max = p.max;
        r.log = p.log;
        r.choices = p.choices;
        r.help = p.help;
        st.params.push_back(std::move(r));
    }
    for (const caliper_live::ControlAction& a : c->actions) {
        cb::RunAction r;
        r.name = a.name;
        r.help = a.help;
        r.running = a.running;
        r.queued = link_->action_waiting(a);
        st.actions.push_back(std::move(r));
    }
    return st;
}

json AppRunControl::progress_state() {
    json prog = cb::RunControl::progress_state();
    if (prog.is_object()) return prog;
    if (!runner_) return nullptr;
    const std::vector<cb::RunEntry> runs = runner_->list();
    const double now = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    for (const cb::RunEntry& r : runs) {
        if (r.state != "starting") continue;
        auto [it, inserted] = starting_since_.emplace(r.id, now);
        (void)inserted;
        return json{{"state", "starting"},
                    {"stage", "starting"},
                    {"label", "Starting model process"},
                    {"done", nullptr},
                    {"total", nullptr},
                    {"started_at", it->second},
                    {"elapsed_s", std::max(0.0, now - it->second)},
                    {"error", nullptr},
                    {"panels", json::object()}};
    }
    starting_since_.clear();
    if (!link_ || !link_->attached()) {
        for (auto it = runs.rbegin(); it != runs.rend(); ++it) {
            if (it->state == "running" || it->state == "paused" || it->state == "finished") break;
            if (it->state == "failed") {
                const std::string err = it->error && !it->error->empty() ? *it->error : "The managed run failed.";
                return json{{"state", "error"},
                            {"stage", "error"},
                            {"label", "Run failed"},
                            {"done", nullptr},
                            {"total", nullptr},
                            {"started_at", nullptr},
                            {"elapsed_s", 0.0},
                            {"error", err},
                            {"panels", json::object()}};
            }
        }
    }
    return nullptr;
}

cb::Error AppRunControl::send(const std::string& op, const std::string& name, const json& value, std::int64_t count) {
    return send_net(op, name, to_net(value), count);
}

cb::Error AppRunControl::send_net(const std::string& op, const std::string& name, const caliper_net::Json& value,
                                  std::int64_t count) {
    if (!link_ || !link_->attached())
        return cb::Error(cb::kRunNotAttached, "No script is attached to Caliper.");
    const caliper_live::ControlAccess access = link_->access();
    if (!access.allowed)
        return cb::Error(cb::kRunControlNotAllowed,
                         sentence(access.why.empty() ? "the connection takes no control" : access.why));
    const auto n = static_cast<uint32_t>(
        std::min<std::int64_t>(std::max<std::int64_t>(count, 1), std::numeric_limits<uint32_t>::max()));
    const std::string why = link_->send(op, name, value, n);
    if (why.empty()) return {};
    const caliper_live::Controls* c = link_->controls();
    if (op != CALIPER_NET_OP_SET && c && c->run_state == CALIPER_NET_RUN_NONE)
        return cb::Error(cb::kRunNoStep, "The script " + link_->script() +
                                             " has not made its first step, and it takes this request only at a step.");
    return cb::Error(cb::kRunRefused, sentence(why));
}

cb::Error AppRunControl::set_param(const std::string& name, const json& value) {
    return send(CALIPER_NET_OP_SET, name, value, 0);
}

cb::Error AppRunControl::run_action(const std::string& name) { return send(CALIPER_NET_OP_RUN, name, json(), 0); }

cb::Error AppRunControl::pause(cb::RunPauseOp op, std::int64_t count) {
    switch (op) {
        case cb::RunPauseOp::pause: return send(CALIPER_NET_OP_PAUSE, "", json(), 0);
        case cb::RunPauseOp::resume: return send(CALIPER_NET_OP_RESUME, "", json(), 0);
        case cb::RunPauseOp::step: return send(CALIPER_NET_OP_STEP, "", json(), count);
    }
    return send(CALIPER_NET_OP_PAUSE, "", json(), 0);
}

std::vector<cb::InterventionPoint> intervention_points_of(const json& interventions) {
    std::vector<cb::InterventionPoint> out;
    if (!interventions.is_object() || !interventions.contains("points") || !interventions["points"].is_array())
        return out;
    for (const json& p : interventions["points"]) {
        if (!p.is_object()) continue;
        cb::InterventionPoint q;
        q.point = p.value("point", std::string());
        q.kind = p.value("kind", std::string("module"));
        q.module = p.value("module", q.point);
        q.head = opt_int(p, "head");
        if (p.contains("probe") && p["probe"].is_string()) q.probe = p["probe"].get<std::string>();
        q.layer = opt_int(p, "layer");
        if (p.contains("pattern")) {
            if (p["pattern"].is_null()) q.pattern.emplace(std::nullopt);
            else if (p["pattern"].is_string()) q.pattern.emplace(p["pattern"].get<std::string>());
        }
        q.type = p.is_object() && p.contains("type") && p["type"].is_string() ? p["type"].get<std::string>() : "";
        if (p.contains("shape") && p["shape"].is_array()) {
            std::vector<std::int64_t> shape;
            for (const json& d : p["shape"])
                if (d.is_number_integer()) shape.push_back(d.get<std::int64_t>());
            q.shape = std::move(shape);
        }
        if (!q.point.empty()) out.push_back(std::move(q));
    }
    return out;
}

std::vector<cb::Intervention> interventions_of(const json& interventions) {
    std::vector<cb::Intervention> pending, rest;
    if (!interventions.is_object() || !interventions.contains("active") || !interventions["active"].is_array())
        return pending;
    for (const json& a : interventions["active"]) {
        if (!a.is_object()) continue;
        cb::Intervention i;
        i.specification = a;
        i.point = a.value("point", std::string());
        i.op = cb::intervention_op(a);
        i.from_step = opt_int(a, "from_step");
        i.until_step = opt_int(a, "until_step");
        i.since_step = opt_int(a, "since_step");
        i.state = a.value("state", std::string("pending"));
        if (i.point.empty()) continue;
        (i.state == "pending" ? pending : rest).push_back(std::move(i));
    }
    pending.insert(pending.end(), std::make_move_iterator(rest.begin()), std::make_move_iterator(rest.end()));
    return pending;
}

cb::CommandOutput AppRunControl::interpret(const std::string& method, const json& params, std::uint32_t request) {
    if (!link_ || !link_->attached()) return cb::CommandOutput::fail(cb::Error(cb::kRunNotAttached, "No stream is attached."));
    const auto result = from_net_json(link_->interpret(method, to_net_json(params), request));
    if (result.contains("error")) {
        const auto& error = result["error"];
        return cb::CommandOutput::fail(
            cb::Error(error.value("code", caliper_codes::kInterpretRefused), error.value("message", "The request failed.")));
    }
    return cb::CommandOutput::ok(result);
}

cb::CommandOutput AppRunControl::interpret_with_binary(
    const std::string& method,
    const json& params,
    std::uint32_t request,
    const cb::EvalBinaryPayload& payload) {
    if (!payload.bytes || payload.bytes->empty())
        return interpret(method, params, request);
    if (!link_ || !link_->attached()) return cb::CommandOutput::fail(cb::Error(cb::kRunNotAttached, "No stream is attached."));
    const auto result = from_net_json(
        link_->interpret_with_section(method, to_net_json(params), request, payload.shape, payload.bytes));
    if (result.contains("error")) {
        const auto& error = result["error"];
        return cb::CommandOutput::fail(
            cb::Error(error.value("code", caliper_codes::kInterpretRefused), error.value("message", "The request failed.")));
    }
    return cb::CommandOutput::ok(result);
}

bool AppRunControl::interventions_supported() {
    return link_ && link_->attached() && interventions_json(link_->controls()).is_object();
}

std::vector<cb::InterventionPoint> AppRunControl::intervention_points() {
    if (!link_ || !link_->attached()) return {};
    return intervention_points_of(interventions_json(link_->controls()));
}

std::vector<cb::Intervention> AppRunControl::interventions() {
    if (!link_ || !link_->attached()) return {};
    return interventions_of(interventions_json(link_->controls()));
}

cb::Error AppRunControl::intervene_set(const cb::Intervention& i) {
    if (link_ && link_->attached() && !interventions_supported())
        return cb::Error(cb::kInterveneNotSupported, "The script " + link_->script() + " takes no interventions.");
    json set = cb::intervention_set_spec(i);
    return send_net(kOpIntervene, "", to_net_json(json{{"set", std::move(set)}}), 0);
}

cb::Error AppRunControl::intervene_clear(const std::string& point) {
    if (link_ && link_->attached() && !interventions_supported())
        return cb::Error(cb::kInterveneNotSupported, "The script " + link_->script() + " takes no interventions.");
    const json body = point.empty() ? json{{"clear_all", true}} : json{{"clear", point}};
    return send_net(kOpIntervene, "", to_net_json(body), 0);
}

void AppRunControl::feed_interventions(const json& interventions, const json& step, bool baseline,
                                       cb::EventSink& sink) {
    std::map<std::string, json> now;
    for (const cb::Intervention& i : interventions_of(interventions)) {
        if (i.state != "active") continue;
        json key = json::array({i.point, i.op});
        if ((i.op == "clamp" || i.op == "scale") && i.specification.contains("positions")) {
            auto positions = i.specification.at("positions").get<std::vector<std::int64_t>>();
            std::sort(positions.begin(), positions.end());
            key.push_back(i.specification.at("feature"));
            key.push_back(positions);
        }
        now[key.dump()] = {{"point", i.point}, {"op", i.op}, {"step", i.since_step ? json(*i.since_step) : step}};
    }
    if (!baseline) {
        for (const auto& [key, fields] : now) {
            const auto it = applied_.find(key);
            if (it == applied_.end() || it->second != fields) {
                auto event = fields;
                event["change"] = "intervene";
                push_run(sink, std::move(event));
            }
        }
    }
    // A baseline also reports effects that ended while the link was absent.
    for (const auto& [key, fields] : applied_)
        if (!now.count(key))
            push_run(sink, json{{"change", "intervene"}, {"point", fields.at("point")}, {"op", nullptr}, {"step", step}});
    applied_ = std::move(now);
}

void AppRunControl::feed(cb::EventSink& sink, bool detached_by_user) {
    const bool attached = link_ && link_->attached();
    const std::string script = attached ? link_->script() : std::string();
    if (attached != attached_ || (attached && script != script_)) {
        json fields{{"change", "attach"}, {"attached", attached}, {"script", attached ? script : script_}};
        if (detached_by_user) {
            cb::Event event;
            event.kind = cb::EventKind::run;
            event.origin = "ui";
            fields["end"] = "normal";
            event.fields = std::move(fields);
            sink.push(std::move(event));
        } else {
            push_run(sink, std::move(fields));
        }
        if (attached_ && !attached) {   // what the script applied stays known for its return
            dropped_script_ = script_;
            dropped_ = std::move(applied_);
        }
        attached_ = attached;
        script_ = attached ? script : std::string();
        have_ = false;
        version_ = 0;
        run_state_ = CALIPER_NET_RUN_NONE;
        params_.clear();
        results_.clear();
        applied_.clear();
        if (attached) {
            if (script == dropped_script_) applied_ = std::move(dropped_);
            dropped_.clear();
            dropped_script_.clear();
        }
    }
    if (!attached) return;
    const caliper_live::Controls* c = link_->controls();
    if (!c) return;
    const bool baseline = !have_;
    if (baseline || c->version != version_) {
        const json step = c->has_step ? json(c->step) : json();
        if (c->run_state != run_state_)
            push_run(sink, json{{"change", "state"}, {"state", c->run_state}, {"step", step}});
        std::map<std::string, std::pair<json, json>> now;
        for (const caliper_live::ControlParam& p : c->params) {
            json value = from_net(p.value);
            json pending = from_net(p.pending);
            const auto it = params_.find(p.name);
            // A value the script applied: it changed, or the pending value it
            // held has gone. The baseline's values are registrations.
            if (!baseline && it != params_.end() &&
                (it->second.first != value || (!it->second.second.is_null() && pending.is_null())))
                push_run(sink, json{{"change", "param"}, {"name", p.name}, {"value", value}, {"step", step}});
            now[p.name] = {std::move(value), std::move(pending)};
        }
        params_ = std::move(now);
        feed_interventions(interventions_json(c), step, baseline, sink);
        run_state_ = c->run_state;
        version_ = c->version;
        have_ = true;
    }
    for (const caliper_live::ControlAction& a : c->actions) {
        const caliper_live::RunLink::ActionResult r = link_->action_result(a.name);
        std::uint64_t& seen = results_[a.name];
        if (r.at_ns == 0 || r.at_ns == seen) continue;
        if (!baseline)
            push_run(sink, json{{"change", "action"}, {"name", a.name}, {"status", r.error ? "error" : "ok"},
                                {"text", r.text}});
        seen = r.at_ns;
    }
}

struct AppSession::Impl {
    enum class State { idle, opening, opened, ready, failed, closed };
    enum class Capture { none, armed, ready, failed };
    struct Line {
        std::string name, origin, error, allowed_by;
        bool ok = true;
        bool own = false;   // from the "ui" origin and done: the person's own action
    };
    struct ActivityLog {
        std::string event, object, detail;
    };

    // SessionHost for the session, alive while the session holds it.
    struct HostBinding final : cb::SessionHost {
        Impl* im;
        explicit HostBinding(Impl* i) : im(i) {}
        cb::CommandOutput app_info() override { return im->app_info(); }
        cb::CommandOutput app_detach(const std::string& attachment) override {
            if (!im->hooks.detach || !im->hooks.detach(attachment))
                return failed(cb::kRunNotAttached, "The requested script is no longer attached.");
            im->run_ctl.feed(im->session->events(), true);
            return cb::CommandOutput::ok({{cmd::AppDetachResult::kDetached, true},
                                          {cmd::AppDetachResult::kEnd, cmd::AppDetachResult::kEndNormal}});
        }
        cb::CommandOutput app_open_tab(const std::string& id) override {
            if (!im->hooks.open_tab) return SessionHost::app_open_tab(id);
            if (auto why = im->hooks.open_tab(id)) return cb::CommandOutput::fail(std::move(why));
            return cb::CommandOutput::ok({{cmd::AppOpenTabResult::kId, id}});
        }
        cb::CommandOutput app_decide_save(const std::string& question, cb::SaveAnswer answer) override {
            if (!im->hooks.decide_save || !im->hooks.decide_save(question, answer))
                return failed(caliper_codes::kCommandNotAvailable, "This question is no longer open.", "args.question");
            return cb::CommandOutput::ok({{cmd::AppDecideSaveResult::kQuestion, question}});
        }
        cb::CommandOutput app_stop_instrument(const std::string& id) override {
            if (!im->hooks.stop_instrument || !im->hooks.stop_instrument(id))
                return failed(caliper_codes::kCommandNotAvailable, "This instrument has no active process.", "args.id");
            return cb::CommandOutput::ok({{cmd::AppStopInstrumentResult::kStopped, true}});
        }
        cb::CommandOutput app_instruments() override { return im->app_instruments(); }
        // The session always says who asked (app_launch(id, inv) below);
        // a launch with no origin is refused rather than taken as the person's.
        cb::CommandOutput app_launch(const std::string&) override {
            return failed(caliper_codes::kCommandNotAvailable, "app.launch needs the origin of whoever asked.");
        }
        cb::CommandOutput app_launch(const std::string& id, const cb::CommandInvocation& inv) override {
            return im->app_launch(id, {cb::command_origin_name(inv.origin), inv.client, inv.agent_turn, inv.group, inv.turn_open,
                                       inv.connection});
        }
        std::optional<std::string> started_library(const std::string& id) override {
            if (!im->hooks.launch) return std::nullopt;   // app_launch() refuses it
            return im->hooks.started_library ? im->hooks.started_library(id) : std::string();
        }
        bool shipped_run(const std::string& script, const std::vector<std::string>& args) override {
            return im->hooks.shipped_run && im->hooks.shipped_run(script, args);
        }
        cb::CommandOutput render_panel(const cb::blueprint::Blueprint& blueprint, const cb::PanelData& data, int width,
                                       int height) override {
            return im->render_panel(blueprint, data, width, height);
        }
        cb::CommandOutput check_blueprint(const cb::blueprint::Blueprint& blueprint,
                                          const std::vector<cb::PanelData>& panels, int width, int height) override {
            return im->check_blueprint(blueprint, panels, width, height, cb::BlueprintCheckOptions{});
        }
        cb::CommandOutput check_blueprint(const cb::blueprint::Blueprint& blueprint,
                                          const std::vector<cb::PanelData>& panels, int width, int height,
                                          const cb::BlueprintCheckOptions& options) override {
            return im->check_blueprint(blueprint, panels, width, height, options);
        }
        cb::CommandOutput capture_frame() override { return im->capture_frame(); }
        cb::CommandOutput camera_command(const std::string& name, const json& args) override {
            return im->camera_command(name, args);
        }
    };

    std::unique_ptr<AppSession> previous;
    Options opt;
    Hooks hooks;
    std::thread::id frame_thread;
    uint64_t frames = 0;
    uint64_t stream_wait_job = 0;
    uint64_t stream_cursor = 0;

    mutable std::mutex m;   // everything up to `in_flight`
    std::condition_variable cv;
    bool started = false;
    State state = State::idle;
    std::optional<cb::End> close_request;
    std::shared_ptr<cb::JobControl> open_control;
    std::unique_ptr<cb::Session> opened;    // made on the worker, not adopted yet
    std::unique_ptr<cb::Session> session;   // adopted by the frame thread
    std::string error;
    std::string error_where;   // File or location for the local report and script.
    bool restored = false;
    double open_ms = 0.0;
    bool failure_reported = false;
    int in_flight = 0;   // worker jobs that make or use the session
    std::thread open_worker;   // The single workspace open without a host job system.
    std::shared_ptr<HostBinding> binding;
    AppRunControl run_ctl;   // the session's run control from its adoption until close()
    std::atomic<cb::ModelRunner*> runner{nullptr};   // the session's model runner from its adoption until close()
    std::atomic<cb::ProgramHost*> program_host{nullptr};   // the hosts of GPU programs and draw halves, likewise
    std::atomic<cb::DrawStatusHost*> draw_host{nullptr};

    std::mutex lines_m;
    std::vector<Line> lines;   // from the journal, any thread
    std::vector<ActivityLog> activity_logs;   // from worker callbacks, flushed on the frame thread
    std::vector<AppSession::Applied> applied;   // under lines_m: what a mode or a rule let run, the newest 64
    std::atomic<uint64_t> journaled{0};        // every journaled command
    std::atomic<uint64_t> piece_files_revision{0};
    std::atomic<uint64_t> blueprints_opened{0};       // every instrument.open, and an agent's blueprint.new or blueprint.open, that succeeded
    std::atomic<uint64_t> agent_blueprints_opened{0};   // of those, the ones an agent sent
    std::atomic<uint64_t> documents_opened{0};   // every replacement of the open document, from any origin
    std::atomic<uint64_t> instruments_saved{0};  // saved file changes, including history

    // Caliper API's gateway (command_gateway()), and the pending approvals as
    // the last frame read them for its approval lookups.
    std::shared_ptr<GatewayCore> gateway;
    std::mutex pending_m;
    std::vector<cb::PendingApproval> pending;

    // capture.frame: touched on the frame thread only.
    Capture cap = Capture::none;
    uint32_t cap_w = 0, cap_h = 0;
    std::vector<uint8_t> cap_px;
    std::vector<std::string> cap_unsettled;
    std::string cap_why;

    std::mutex renderer_m;
    std::shared_ptr<PanelRenderSeam> renderer;
    AppSession::CameraSeam camera_seam;   // under renderer_m

    std::thread script;
    std::atomic<bool> script_on{false};

    std::mutex err_m;
    void queue_activity_log(std::string event, std::string object, std::string detail) {
        std::lock_guard<std::mutex> lock(lines_m);
        activity_logs.push_back({std::move(event), std::move(object), std::move(detail)});
    }

    struct InFlightGuard {
        Impl* im;
        explicit InFlightGuard(Impl* im) : im(im) {}
        InFlightGuard(const InFlightGuard&) = delete;
        InFlightGuard& operator=(const InFlightGuard&) = delete;
        ~InFlightGuard() {
            std::lock_guard<std::mutex> lock(im->m);
            --im->in_flight;
            im->cv.notify_all();
        }
    };

    void say(const std::string& line) {
        std::lock_guard<std::mutex> lock(err_m);
        if (!hooks.err) {
            write_stderr_line(kSessionLogPrefix + line);
            return;
        }
        *hooks.err << kSessionLogPrefix << line << std::endl;
    }

    void log(const std::string& event, const std::string& object, const std::string& detail) {
        if (hooks.log) hooks.log(event, object, detail);
    }

    std::string run(const std::string& label, HostJob job) {
        if (hooks.run_job) return hooks.run_job(label, std::move(job));
        try {
            // The worker of a refused open takes m before it returns, thus its join comes first.
            if (open_worker.joinable()) open_worker.join();
            // The worker reports its return under m. Publish its handle first.
            std::lock_guard<std::mutex> lock(m);
            open_worker = std::thread(std::move(job));
        } catch (const std::system_error&) {
            return "The job could not start a worker thread.";
        }
        return {};
    }

    // ---- opening ---------------------------------------------------------

    // Only an action tries a refused open again. A caller that runs in each frame gives false.
    void ensure_open(bool action = false) {
        {
            std::lock_guard<std::mutex> lock(m);
            if (!started || close_request) return;
            if (action && state == State::failed) {
                state = State::idle;
                error.clear();
                error_where.clear();
                failure_reported = false;
            }
            if (state != State::idle) return;
            open_control = std::make_shared<cb::JobControl>();
            state = State::opening;
            ++in_flight;
        }
        std::string refusal = run("workspace", {open_control, [this](cb::JobControl* control) {
            InFlightGuard guard{this};
            const auto t0 = Clock::now();
            // Release the previous workspace lock before opening even the same folder again.
            if (previous) {
                // The constructor already closed its queue with the reason of the workspace change.
                previous->close();
                for (auto& item : previous->impl_->activity_logs)
                    queue_activity_log(std::move(item.event), std::move(item.object), std::move(item.detail));
                previous.reset();
            }
            cb::SessionOptions so;
            so.events = opt.events;
            so.scope_instrument_evaluations = true;
            so.on_instruments_changed = [this] {
                instruments_saved.fetch_add(1, std::memory_order_acq_rel);
                piece_files_revision.fetch_add(1, std::memory_order_acq_rel);
            };
            so.on_instrument_warning = [this](const std::string& detail) {
                queue_activity_log("instrument warning", "workspace", detail);
            };
            so.journal.on_append = [this](const cb::JournalEvent& e) { note(e); };
            so.on_blueprint_revealed = [this](cb::CommandOrigin origin) {
                const bool agent = origin == cb::CommandOrigin::agent || origin == cb::CommandOrigin::mcp;
                if (agent) agent_blueprints_opened.fetch_add(1, std::memory_order_acq_rel);
                blueprints_opened.fetch_add(1, std::memory_order_acq_rel);
            };
            so.on_state_problem = [this](const cb::Error& e) { queue_activity_log("session", e.code, e.message); };
            so.permissions_file = opt.permissions_file;
            so.protected_files = opt.protected_files;
            cb::Session::Open o = cb::Session::open(caliper_ui::luau_checks(), opt.workspace, std::move(so), control);
            const bool recovered_document = o.session && o.session->displayed_open_blueprint().has_value();
            std::lock_guard<std::mutex> lock(m);
            open_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
            if (o.session) {
                restored = recovered_document;
                opened = std::move(o.session);
                if (state == State::opening) state = State::opened;
            } else {
                error = o.error.message.empty() ? o.error.code : o.error.message;
                error_where = std::move(o.error.where);
                if (state == State::opening) state = State::failed;
            }
            return o.error.code == caliper_codes::kCommandCancelled ? cb::EndReason::cancelled : cb::EndReason::normal;
        }});
        if (!refusal.empty()) {
            InFlightGuard guard{this};
            std::lock_guard<std::mutex> lock(m);
            if (state == State::opening) {
                error = std::move(refusal);
                state = State::failed;
            }
        }
    }

    // The frame thread takes the session the worker opened, or reports why
    // it could not.
    void adopt() {
        std::unique_ptr<cb::Session> s;
        std::string why;
        double ms = 0.0;
        {
            std::lock_guard<std::mutex> lock(m);
            if (state == State::opened) {
                s = std::move(opened);
                ms = open_ms;
            } else if (state == State::failed && !failure_reported) {
                failure_reported = true;
                why = error;
                if (!error_where.empty() && error_where != opt.workspace) why += " (" + error_where + ")";
            }
        }
        if (!why.empty()) {
            if (close_request && hooks.stop_workers) std::exchange(hooks.stop_workers, {})();
            say("workspace not opened: " + opt.workspace + ": " + why);
            log("workspace not opened", shown_path(opt.workspace), why);
            if (script_on.load()) {
                write_results_failure("the workspace could not be opened: " + why);
                script_on.store(false);
            }
            return;
        }
        if (!s) return;
        s->queue().bind_to_current_thread([this](cb::CommandOrigin origin) {
            // An unsupported renderer must reach the handler to report its reason.
            if (!hooks.capture_unavailable.empty() || !hooks.request_capture) return true;
            if (cap == Capture::none) {
                cap_unsettled.clear();
                cap = Capture::armed;
                hooks.request_capture(caliper_api::capture_content(cb::command_origin_name(origin)));
            }
            return cap != Capture::armed;
        });
        binding = std::make_shared<HostBinding>(this);
        s->set_host(binding);
        s->set_run_control(&run_ctl);
        run_ctl.set_model_runner(runner.load());
        s->set_model_runner(runner.load());
        if (!restored) s->set_program_host(program_host.load());
        s->set_draw_host(draw_host.load());
        cb::Session* raw = s.get();
        {
            std::lock_guard<std::mutex> lock(m);
            session = std::move(s);
            state = State::ready;
            if (close_request) submit_close();
            cv.notify_all();
        }
        char took[32];
        std::snprintf(took, sizeof took, "%.0f ms", ms);
        say("workspace " + opt.workspace + " (" + opt.from + ") opened in " + took);
        log("workspace", shown_path(opt.workspace), opt.from);
        // Said once where it shows in every run, also one with no status bar.
        if (const std::string allow_all = allow_all_status(*raw->permission_snapshot()); !allow_all.empty()) {
            say(allow_all + ", as saved in agent-permissions.json");
            log("allow all", allow_all, "");
        }
        // After a refused open the script has its result already.
        if (script_on.load() && !close_request) script = std::thread([this, raw] { run_script(*raw); });
    }

    // ---- the frame loop ----------------------------------------------------

    // Said once for each reload of the permissions file, as at open: Allow
    // all while it is on, and the count of errors while the file has any.
    void say_permissions_reloaded(const cb::Session& s) {
        std::string detail = "reloaded";
        if (const std::string allow_all = allow_all_status(*s.permission_snapshot()); !allow_all.empty()) detail += ", " + allow_all;
        if (const std::size_t n = s.permission_errors().count; n > 0)
            detail += ", " + std::to_string(n) + (n == 1 ? " error" : " errors") + ", so it grants nothing";
        say("agent-permissions.json " + detail);
        log("permissions", "agent-permissions.json", detail);
    }

    void note(const cb::JournalEvent& e) {
        const bool agent = e.origin == cb::CommandOrigin::agent || e.origin == cb::CommandOrigin::mcp;
        bool staged_new = false;
        if (e.ok && e.name == "blueprint.new") {
            if (e.args.is_object()) {
                const auto it = e.args.find("staged");
                if (it != e.args.end() && it->is_boolean() && it->get<bool>()) {
                    staged_new = true;
                }
            }
            if (!staged_new) {
                if (cb::Session* s = ready_session()) {
                    staged_new = s->open_blueprint_staged();
                }
            }
        }
        if (e.ok && (e.name == "instrument.open" || (e.name == "blueprint.new" && !staged_new) || e.name == "blueprint.open"))
            documents_opened.fetch_add(1, std::memory_order_acq_rel);
        if (e.ok && (e.name == "instrument.open" ||
                     (agent && ((e.name == "blueprint.new" && !staged_new) || e.name == "blueprint.open")))) {
            if (agent) agent_blueprints_opened.fetch_add(1, std::memory_order_acq_rel);
            blueprints_opened.fetch_add(1, std::memory_order_acq_rel);
        }
        if (e.ok && (e.name == "piece.copy" || e.name == "piece.update" || e.name == "piece.save" || e.name == "piece.remove"))
            piece_files_revision.fetch_add(1, std::memory_order_acq_rel);
        journaled.fetch_add(1, std::memory_order_acq_rel);
        Line l;
        l.name = e.name;
        l.origin = cb::command_origin_name(e.origin);
        // A failure is news, also of the person's own command: it goes to log.
        l.own = e.origin == cb::CommandOrigin::ui && e.ok;
        l.ok = e.ok;
        l.error = e.error;
        l.allowed_by = e.allowed_by;
        std::lock_guard<std::mutex> lock(lines_m);
        lines.push_back(std::move(l));
        if (e.ok && !e.allowed_by.empty()) {
            applied.push_back({e.seq, e.name, cb::command_origin_name(e.origin), e.allowed_by});
            if (applied.size() > 64) applied.erase(applied.begin());
        }
    }

    void flush_lines() {
        std::vector<Line> ls;
        std::vector<ActivityLog> activity;
        {
            std::lock_guard<std::mutex> lock(lines_m);
            ls.swap(lines);
            activity.swap(activity_logs);
        }
        for (const Line& l : ls) {
            // The origin leads, so it stays in view when a long path widens
            // the OBJECT column; DETAIL holds the error code of a failure.
            // A command a mode or a rule let run without a card says what did.
            const std::string detail = !l.ok ? l.error : l.allowed_by.empty() ? std::string() : "allowed by " + l.allowed_by;
            if (l.own && hooks.log_own) hooks.log_own(l.origin + " command", l.name, detail);
            else log(l.origin + " command", l.name, detail);
            say("command " + l.name + " (" + l.origin + ")" + (detail.empty() ? std::string() : ": " + detail));
        }
        for (const ActivityLog& p : activity) {
            log(p.event, p.object, p.detail);
        }
    }

    void pump(cb::Session& s) {
        cb::CommandQueue& q = s.queue();
        const auto deadline =
            Clock::now() + std::chrono::microseconds((int64_t)(opt.budget_ms * 1000.0));
        std::size_t ran = 0;
        // Check the frame budget between commands. A pending readback stops the drain.
        while (ran < opt.max_per_frame && q.drain(1)) {
            // A request can fail validation before the capture handler consumes its frame.
            if (cap == Capture::ready || cap == Capture::failed) {
                cap = Capture::none;
                cap_px.clear();
            }
            ++ran;
            if (Clock::now() >= deadline) break;
        }
    }

    std::optional<std::string> requested_detach;
    std::set<std::string> requested_stops;
    // A command of the run bar, from the click to its result.
    struct RunBarControl {
        std::string op, name, attachment;
        cb::CommandInvocation invocation;          // until the queue takes it
        std::future<cb::CommandResult> result;     // from then on
    };
    // The first click can open a lazy workspace. Keep it until adoption creates the queue.
    std::vector<RunBarControl> opening_controls;
    std::vector<RunBarControl> sent_controls;

    void send_run_control(cb::Session& s, RunBarControl control) {
        control.result = s.queue().submit(std::move(control.invocation));
        sent_controls.push_back(std::move(control));
    }

    void refuse_run_control(const RunBarControl& control, const std::string& why) {
        if (auto* link = run_ctl.link())
            link->show_refusal(control.op, control.name, why, control.attachment == run_ctl.control_session());
    }

    // The bar shows each refusal of the command layer, as it shows a refusal of the script.
    void note_run_controls() {
        for (auto it = sent_controls.begin(); it != sent_controls.end();) {
            if (it->result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                ++it;
                continue;
            }
            const cb::CommandResult r = it->result.get();
            if (!r.ok) refuse_run_control(*it, r.error.message.empty() ? r.error.code : r.error.message);
            it = sent_controls.erase(it);
        }
    }

    void frame() {
        caliper_workspace::WorkspaceLock::NoWait no_wait;
        {
            std::lock_guard<std::mutex> lock(m);
            if (!started || state == State::closed) return;
        }
        ++frames;
        // A chosen workspace opens once the first frame has been drawn.
        if (frames == 2) {
            std::error_code ec;
            if (opt.chosen || !opt.script.empty() ||
                std::filesystem::is_regular_file(std::filesystem::path(opt.workspace) / "session/state.json", ec))
                ensure_open();
        }
        adopt();
        flush_lines();
        cb::Session* s = nullptr;
        {
            std::lock_guard<std::mutex> lock(m);
            if (state == State::ready) s = session.get();
        }
        if (s && close_request) {
            // The barrier of an earlier capture still needs its readback.
            // Each worker posts its reply through this same drain.
            pump(*s);
            note_run_controls();
            flush_lines();
            return;
        }
        if (s) run_ctl.feed(s->events());
        // A change of agent-permissions.json on disk shows in Settings, the
        // chat header, the banner and the status bar from this frame on.
        if (s && s->refresh_permissions()) say_permissions_reloaded(*s);
        if (!s) {
            if (const std::string why = open_failure(); !why.empty()) {
                for (const auto& control : opening_controls) refuse_run_control(control, why);
                opening_controls.clear();
                // Detach and Stop act on the app itself, thus they also work without a session.
                if (auto attachment = std::exchange(requested_detach, {}); attachment && hooks.detach)
                    hooks.detach(*attachment);
                for (const auto& id : std::exchange(requested_stops, {}))
                    if (hooks.stop_instrument) hooks.stop_instrument(id);
            }
            return;
        }
        for (auto& control : opening_controls) send_run_control(*s, std::move(control));
        opening_controls.clear();
        s->reconcile_hosts();
        if (requested_detach) {
            cb::CommandInvocation invocation;
            invocation.name = "app.detach";
            invocation.origin = cb::CommandOrigin::ui;
            invocation.args = json::object();
            if (!requested_detach->empty()) invocation.args["attachment"] = *requested_detach;
            s->queue().submit(std::move(invocation));
            requested_detach.reset();
        }
        for (const auto& id : requested_stops) {
            cb::CommandInvocation invocation;
            invocation.name = "app.stop_instrument";
            invocation.args = {{"id", id}};
            invocation.origin = cb::CommandOrigin::ui;
            s->queue().submit(std::move(invocation));
        }
        requested_stops.clear();
        pump(*s);
        note_run_controls();
        flush_lines();
        // The API reads the cards of this frame.
        std::shared_ptr<GatewayCore> current_gateway;
        {
            std::lock_guard<std::mutex> lock(m);
            current_gateway = gateway;
        }
        if (current_gateway) {
            std::vector<cb::PendingApproval> p = s->registry().pending_approvals();
            std::lock_guard<std::mutex> lock(pending_m);
            pending = std::move(p);
        }
    }

    // The adopted session, or null; any thread.
    cb::Session* ready_session() {
        std::lock_guard<std::mutex> lock(m);
        return state == State::ready ? session.get() : nullptr;
    }

    // Why the workspace could not be opened, once that is known; any thread.
    std::string open_failure() {
        std::lock_guard<std::mutex> lock(m);
        return state == State::failed ? (error.empty() ? std::string("unknown") : error) : std::string();
    }

    // ---- SessionHost --------------------------------------------------------

    cb::CommandOutput app_info() {
        if (!hooks.info_json) return failed(caliper_codes::kCommandNotAvailable, "app.info is not available here.");
        json j = parse_object(hooks.info_json());
        if (j.is_null()) return failed(caliper_codes::kCommandFailed, "The app's information could not be read.");
        return cb::CommandOutput::ok(std::move(j));
    }

    cb::CommandOutput app_instruments() {
        if (!hooks.instruments_json) return failed(caliper_codes::kCommandNotAvailable, "app.instruments is not available here.");
        json j = parse_object(hooks.instruments_json());
        if (j.is_null()) return failed(caliper_codes::kCommandFailed, "The app's instruments could not be listed.");
        return cb::CommandOutput::ok(std::move(j));
    }

    cb::CommandOutput app_launch(const std::string& id, const caliper_api::CommandSource& source) {
        if (!hooks.launch) return failed(caliper_codes::kCommandNotAvailable, "app.launch is not available here.");
        const LaunchOutcome o = hooks.launch(id, source);
        if (o.status == 200) {
            json j = parse_object(o.body);
            if (j.is_null()) return failed(caliper_codes::kAppLaunchFailed, "The launch gave no result.", "args.id");
            return cb::CommandOutput::ok(std::move(j));
        }
        return failed(o.code.empty() ? caliper_codes::kAppLaunchFailed : o.code, o.body, "args.id");
    }

    cb::CommandOutput render_panel(const cb::blueprint::Blueprint& blueprint, const cb::PanelData& data, int width, int height) {
        std::shared_ptr<PanelRenderSeam> r;
        {
            std::lock_guard<std::mutex> lock(renderer_m);
            r = renderer;
        }
        if (!r)
            return failed(caliper_codes::kCommandNotAvailable,
                          "panel.render needs the blueprint runtime, which this build of the app does not have yet.");
        return r->render_panel(blueprint, data, width, height);
    }

    cb::CommandOutput check_blueprint(const cb::blueprint::Blueprint& blueprint, const std::vector<cb::PanelData>& panels,
                                      int width, int height, const cb::BlueprintCheckOptions& options) {
        std::shared_ptr<PanelRenderSeam> r;
        {
            std::lock_guard<std::mutex> lock(renderer_m);
            r = renderer;
        }
        if (!r)
            return failed(caliper_codes::kCommandNotAvailable,
                          "blueprint.check needs the blueprint runtime, which this build of the app does not have yet.");
        return r->check_blueprint(blueprint, panels, width, height, options);
    }

    cb::CommandOutput camera_command(const std::string& name, const json& args) {
        AppSession::CameraSeam seam;
        std::shared_ptr<PanelRenderSeam> offscreen;
        {
            std::lock_guard<std::mutex> lock(renderer_m);
            seam = camera_seam;
            offscreen = renderer;
        }
        // A visible page can have a different instrument with the same panel id.
        if (auto* session = ready_session(); session && session->open_blueprint_staged()) {
            if (!offscreen) return failed(caliper_codes::kCommandNotAvailable, name + " needs the offscreen renderer.");
            return offscreen->staged_camera(*session, name, args);
        }
        if (!seam)
            return failed(caliper_codes::kCommandNotAvailable, name + " needs the blueprint page of the app, which is not open.");
        return seam(name, args);
    }

    struct CapturedImage final : cb::DeferredResult {
        decltype(Hooks::encode_png) encode;
        std::vector<std::string> unsettled;
        std::vector<uint8_t> pixels;
        uint32_t width, height;

        json write(cb::Error& error) const override {
            std::string png;
            if (!encode || !encode(pixels.data(), width, height, &png)) {
                error = cb::Error(caliper_codes::kCaptureUnavailable, "The frame could not be encoded as a PNG.");
                return nullptr;
            }
            return {{cmd::CaptureFrameResult::kPngBase64, base64(png)},
                    {cmd::CaptureFrameResult::kWidth, width},
                    {cmd::CaptureFrameResult::kHeight, height},
                    {cmd::CaptureFrameResult::kUnsettled, unsettled}};
        }
    };

    cb::CommandOutput capture_frame() {
        const Capture c = cap;
        cap = Capture::none;
        if (c == Capture::ready) {
            auto image = std::make_shared<CapturedImage>();
            image->encode = hooks.encode_png;
            image->pixels = std::move(cap_px);
            image->unsettled = std::move(cap_unsettled);
            image->width = cap_w;
            image->height = cap_h;
            auto result = cb::CommandOutput::ok(json::object());
            result.deferred = std::move(image);
            return result;
        }
        if (c == Capture::failed) return failed(caliper_codes::kCaptureUnavailable, cap_why);
        if (!hooks.capture_unavailable.empty()) return failed(caliper_codes::kCaptureUnavailable, hooks.capture_unavailable);
        return failed(caliper_codes::kCaptureUnavailable,
                      "capture.frame waits for the next frame, so it runs only through the command queue.");
    }

    // ---- the command script ---------------------------------------------------

    void write_results_failure(const std::string& why) {
        if (opt.results.empty()) return;
        std::ofstream out(opt.results, std::ios::binary | std::ios::trunc);
        out << json{{"done", true}, {"commands", 0}, {"failed", 0}, {"error", why}}.dump() << "\n";
    }

    void run_script(cb::Session& s) {
        std::ifstream in(opt.script, std::ios::binary);
        std::ofstream out;
        if (!opt.results.empty()) out.open(opt.results, std::ios::binary | std::ios::trunc);
        auto write = [&](const json& j) {
            if (!out) return;
            out << j.dump(-1, ' ', false, json::error_handler_t::replace) << "\n";
            out.flush();
        };
        int count = 0, failures = 0, line_no = 0;
        if (!in) {
            say("cannot read the command script " + opt.script);
            write({{"done", true}, {"commands", 0}, {"failed", 0}, {"error", "the command script cannot be read"}});
            script_on.store(false);
            return;
        }
        std::string text;
        while (std::getline(in, text)) {
            ++line_no;
            while (!text.empty() && (text.back() == '\r' || text.back() == ' ' || text.back() == '\t'))
                text.pop_back();
            size_t first = text.find_first_not_of(" \t");
            if (first == std::string::npos || text[first] == '#') continue;
            json j = json::parse(text, nullptr, false);
            std::string name;
            std::string approved;   // the approval the script gave, for "approve": true
            cb::CommandResult r;
            if (j.is_discarded() || !j.is_object()) {
                r = cb::CommandResult::failure(
                    "", cb::Error(caliper_codes::kCommandInvalidInvocation, "The line is not a JSON object.", ""));
            } else {
                if (!j.contains("origin")) j["origin"] = "ui";
                if (j.contains("name") && j["name"].is_string()) name = j["name"].get<std::string>();
                // "approve": true approves the line's command, as the person
                // would, when it asks; without it a command that asks answers
                // command.needs_approval and the script goes on, so a script
                // never waits for a decision that nobody can make.
                bool approve = false;
                if (const auto a = j.find("approve"); a != j.end()) {
                    approve = a->is_boolean() && a->get<bool>();
                    j.erase(a);
                }
                cb::CommandInvocationParse p = cb::command_invocation_from_json(j);
                if (p.error) {
                    r = cb::CommandResult::failure("", p.error);
                } else {
                    r = s.queue().submit_following(std::move(p.invocation)).get();
                    if (approve && !r.ok && r.error.code == caliper_codes::kCommandNeedsApproval && !r.approval.empty()) {
                        approved = r.approval;
                        r = s.queue().approve(approved, true).get();
                    }
                }
            }
            ++count;
            if (r.deferred) {
                cb::Error error;
                auto value = cb::command_result_value(r, &error);
                r = error ? cb::CommandResult::failure(r.id, std::move(error))
                          : cb::CommandResult::success(r.id, std::move(value));
            }
            if (!r.ok) {
                ++failures;
                say("script line " + std::to_string(line_no) + ": " + name + ": " + r.error.code + ": " +
                    r.error.message);
            }
            json line = cb::command_result_to_json(r);
            line["line"] = line_no;
            line["name"] = name;
            if (!approved.empty()) line["approved"] = approved;
            write(line);
            if (r.error.code == caliper_codes::kCommandShutdown) break;
        }
        write({{"done", true}, {"commands", count}, {"failed", failures}});
        say("script done: " + std::to_string(count) + " commands, " + std::to_string(failures) + " failed");
        script_on.store(false);
    }

    // ---- shutdown ----------------------------------------------------------

    // Called with m held at the request or at adoption, whichever comes last.
    void submit_close() {
        auto& steps = session->queue().close_steps();
        // The queue closes admission before either set of workers can stop.
        steps.cancel = [commands = std::move(steps.cancel), stop = hooks.stop_workers](
                           const cb::DrainToken& token, const cb::End& end) {
            if (commands) commands(token, end);
            if (stop) stop();
        };
        steps.open = [commands = std::move(steps.open), pending = hooks.workers_pending] {
            return (commands && commands()) || (pending && pending());
        };
        cb::CommandInvocation command;
        command.name = "session.close";
        command.origin = cb::CommandOrigin::ui;
        command.args = {{"end", cb::end_reason_name(close_request->reason)}, {"reason", close_request->message}};
        session->queue().submit(std::move(command));
    }

    // `end` is the reason that the session event gives to each reader.
    void detach(cb::End end) {
        std::shared_ptr<PanelRenderSeam> previous_renderer;
        {
            std::lock_guard<std::mutex> lock(renderer_m);
            previous_renderer = std::move(renderer);
            camera_seam = {};
        }
        if (previous_renderer) previous_renderer->unbind();
        // Commands the API still holds answer command.shutdown from now on.
        std::shared_ptr<GatewayCore> current_gateway;
        {
            std::lock_guard<std::mutex> lock(m);
            current_gateway = gateway;
        }
        if (current_gateway) {
            {
                std::lock_guard<std::mutex> lock(current_gateway->m);
                current_gateway->im = nullptr;
            }
            // The snapshot writes that wait answer command.shutdown; the one that runs ends first.
            current_gateway->encoder.shutdown();
        }
        cb::Session* s = nullptr;
        {
            std::lock_guard<std::mutex> lock(m);
            if (!started || state == State::closed) return;
            if (state == State::opening) open_control->cancel();
            state = State::closed;
            s = session.get();
            cv.notify_all();
        }
        // The close requests the end of each job and drains the replies before
        // the workspace releases its store or the script leaves its wait.
        if (s) s->queue().shutdown(std::move(end));
        if (script.joinable()) script.join();
        script_on.store(false);
        {
            std::unique_lock<std::mutex> lock(m);
            cv.wait(lock, [&] { return in_flight == 0; });
            if (!session && opened) session = std::move(opened);
        }
        if (open_worker.joinable()) open_worker.join();
        if (session) {
            session->set_host(nullptr);
            session->set_run_control(nullptr);
            session->set_model_runner(nullptr);
            session->set_program_host(nullptr);
            session->set_draw_host(nullptr);
        }
        binding.reset();
    }

    void close(cb::End end) {
        detach(std::move(end));
        if (session) {
            session->close();
            session.reset();
            say("workspace " + opt.workspace + " closed");
        }
    }
};

namespace {

std::string shutdown_envelope(const std::string& id) {
    return caliper_api::command_error_json(id, caliper_codes::kCommandShutdown, "The app's builder session has closed.", "");
}

// A command from Caliper API: handed to the session's queue as soon as the
// session is there, by whichever thread asks first whether it is ready.
class AppCommand final : public caliper_api::PendingCommand {
public:
    AppCommand(std::shared_ptr<GatewayCore> core, cb::CommandInvocation inv)
        : core_(std::move(core)), inv_(std::move(inv)) {}

    bool ready() override {
        std::lock_guard<std::mutex> lock(m_);
        if (!inner_) {
            std::lock_guard<std::mutex> c(core_->m);
            if (!core_->im) {
                inner_ = caliper_api::ready_command(shutdown_envelope(inv_.id));
            } else if (cb::Session* s = core_->im->ready_session()) {
                // events.wait: a long poll; page.snapshot: written on the encoder's thread
                inner_ = caliper_api::session_command(*s, std::move(inv_), core_->encoder);
            } else {
                const std::string why = core_->im->open_failure();
                if (why.empty()) return false;   // still opening
                inner_ = caliper_api::ready_command(caliper_api::command_error_json(
                    inv_.id, caliper_codes::kCommandNotAvailable, "The workspace could not be opened: " + why, ""));
            }
        }
        return inner_->ready();
    }

    std::string envelope() override {
        std::lock_guard<std::mutex> lock(m_);
        return inner_ ? inner_->envelope() : shutdown_envelope(inv_.id);
    }

    std::uint64_t completed() const override {
        std::lock_guard<std::mutex> lock(m_);
        return inner_ ? inner_->completed() : 0;
    }

private:
    mutable std::mutex m_;
    std::shared_ptr<GatewayCore> core_;
    cb::CommandInvocation inv_;
    std::unique_ptr<caliper_api::PendingCommand> inner_;
};

class AppGateway final : public caliper_api::CommandGateway {
public:
    explicit AppGateway(std::shared_ptr<GatewayCore> core)
        : core_(std::move(core)),
          table_(caliper_builder::command_table_to_json().dump(-1, ' ', false, json::error_handler_t::replace)),
          agent_table_(agent_table()) {}

    std::string table_json() const override { return table_; }
    // An agent's token is not shown the person's own commands (agents: false):
    // history.undo, history.redo and approval.decide.
    std::string agent_table_json() const override { return agent_table_; }

    // On the frame thread.
    std::unique_ptr<caliper_api::PendingCommand> submit(caliper_api::CommandRequest request) override {
        caliper_api::RequestInvocation r = caliper_api::request_invocation(std::move(request));
        if (!r.refused.empty()) return caliper_api::ready_command(std::move(r.refused));
        {
            std::lock_guard<std::mutex> lock(core_->m);
            if (!core_->im) return caliper_api::ready_command(shutdown_envelope(r.invocation.id));
            core_->im->ensure_open(/*action=*/true);
        }
        auto cmd = std::make_unique<AppCommand>(core_, std::move(r.invocation));
        cmd->ready();   // to the queue now when the session is there
        return cmd;
    }

    // On the frame thread: the queue's outcomes and the pending approvals of
    // the last frame.
    std::string approval_json(const std::string& approval_id, const std::string& browser) override {
        bool decided = false;  // A closed workspace has no retained answers.
        std::vector<cb::PendingApproval> pending;
        {
            std::lock_guard<std::mutex> lock(core_->m);
            if (core_->im) {
                if (cb::Session* s = core_->im->ready_session()) decided = s->registry().approval_decided(approval_id);
                std::lock_guard<std::mutex> p(core_->im->pending_m);
                pending = core_->im->pending;
            }
        }
        return caliper_api::approval_state_json(approval_id, decided, pending, browser);
    }

private:
    std::shared_ptr<GatewayCore> core_;
    const std::string table_;
    const std::string agent_table_;

    static std::string agent_table() {
        json table = caliper_builder::command_table_to_json();
        json kept = json::array();
        for (auto& c : table["commands"])
            if (c.value("agents", true)) kept.push_back(std::move(c));
        table["commands"] = std::move(kept);
        return table.dump(-1, ' ', false, json::error_handler_t::replace);
    }
};

}  // namespace

AppSession::AppSession(std::unique_ptr<AppSession> previous) : impl_(std::make_unique<Impl>()) {
    if (previous) previous->impl_->detach(cb::End(cb::EndReason::normal, "The person closed the workspace."));
    impl_->previous = std::move(previous);
}

AppSession::~AppSession() { close(); }

void AppSession::start(Options options, Hooks hooks) {
    Impl& im = *impl_;
    std::lock_guard<std::mutex> lock(im.m);
    if (im.started) return;
    im.opt = std::move(options);
    {
        std::lock_guard<std::mutex> el(im.err_m);
        im.hooks = std::move(hooks);
    }
    if (im.opt.from.empty()) im.opt.from = im.opt.chosen ? "--workspace" : "default";
    if (im.opt.budget_ms <= 0.0) im.opt.budget_ms = 4.0;
    if (im.opt.max_per_frame == 0) im.opt.max_per_frame = 8;
    im.frame_thread = std::this_thread::get_id();
    // A command script counts as running from now until it is done, or until
    // the workspace fails to open, so `caliper shot` keeps drawing for it.
    im.script_on.store(!im.opt.script.empty());
    im.started = true;
}

void AppSession::frame() { impl_->frame(); }

void AppSession::request_detach(const std::string& attachment) {
    impl_->requested_detach = attachment;
    open_for_action();
}

void AppSession::request_instrument_stop(const std::string& id) {
    impl_->requested_stops.insert(id);
    open_for_action();
}

void AppSession::capture_drawn(bool blueprint, const std::vector<std::string>& changed_inputs) {
    auto& im = *impl_;
    im.cap_unsettled.clear();
    if (!blueprint || !im.session) return;
    const auto frame = im.session->frame_snapshot();
    if (!frame || !frame->page) return;
    for (const auto& panel : frame->page->shown)
        if (panel && (panel->phase() != caliper_builder::ShownPanel::Phase::settled ||
                      std::find(changed_inputs.begin(), changed_inputs.end(), panel->panel()) != changed_inputs.end()))
            im.cap_unsettled.push_back(panel->panel());
}

void AppSession::capture_ready(uint32_t w, uint32_t h, std::vector<uint8_t> rgba) {
    Impl& im = *impl_;
    if (im.cap != Impl::Capture::armed) return;
    im.cap = Impl::Capture::ready;
    im.cap_w = w;
    im.cap_h = h;
    im.cap_px = std::move(rgba);
}

void AppSession::capture_failed(const std::string& why) {
    Impl& im = *impl_;
    if (im.cap != Impl::Capture::armed) return;
    im.cap = Impl::Capture::failed;
    im.cap_why = why;
}

void AppSession::begin_close(cb::End end) {
    auto& im = *impl_;
    std::unique_lock<std::mutex> lock(im.m);
    if (im.close_request || im.state == Impl::State::closed) return;
    im.close_request = std::move(end);
    if (im.state == Impl::State::ready) {
        im.submit_close();
    } else if (im.state == Impl::State::opening) {
        im.open_control->cancel();
    } else if (im.state == Impl::State::idle || im.state == Impl::State::failed) {
        // No queue exists to stop the workers.
        auto stop = std::move(im.hooks.stop_workers);
        lock.unlock();
        if (stop) stop();
    }
}

bool AppSession::closed() const {
    auto& im = *impl_;
    std::lock_guard<std::mutex> lock(im.m);
    if (im.state == Impl::State::closed) return true;
    if (!im.close_request || im.in_flight || im.state == Impl::State::opened) return false;
    if (!im.session) {
        if (im.state == Impl::State::failed && im.hooks.stop_workers) return false;
        return !im.hooks.workers_pending || !im.hooks.workers_pending();
    }
    return im.session->queue().is_shut_down();
}

void AppSession::close() {
    impl_->close(cb::End(cb::EndReason::shutdown, "Caliper App closed."));
    if (std::this_thread::get_id() == impl_->frame_thread) impl_->flush_lines();
}


void AppSession::ensure_open() { impl_->ensure_open(); }

void AppSession::open_for_action() { impl_->ensure_open(/*action=*/true); }

caliper_builder::Session* AppSession::wait_open(std::chrono::milliseconds limit) {
    Impl& im = *impl_;
    im.ensure_open();
    std::unique_lock<std::mutex> lock(im.m);
    if (!im.started) return nullptr;
    if (std::this_thread::get_id() != im.frame_thread)
        im.cv.wait_for(lock, limit, [&] {
            return im.state == Impl::State::ready || im.state == Impl::State::failed ||
                   im.state == Impl::State::closed;
        });
    return im.state == Impl::State::ready ? im.session.get() : nullptr;
}

caliper_builder::Session* AppSession::session() {
    std::lock_guard<std::mutex> lock(impl_->m);
    return impl_->state == Impl::State::ready ? impl_->session.get() : nullptr;
}

bool AppSession::opening() const {
    std::lock_guard<std::mutex> lock(impl_->m);
    return impl_->state == Impl::State::opening || impl_->state == Impl::State::opened;
}

bool AppSession::restored_document() const {
    std::lock_guard<std::mutex> lock(impl_->m);
    return impl_->state == Impl::State::ready && impl_->restored;
}

bool AppSession::activate_restored_document() {
    cb::Session* opened;
    {
        std::lock_guard<std::mutex> lock(impl_->m);
        if (!impl_->restored || !impl_->session) return false;
        impl_->restored = false;
        opened = impl_->session.get();
        opened->set_program_host(impl_->program_host.load());
    }
    opened->reconcile_hosts();
    return true;
}

std::string AppSession::open_error() const {
    std::lock_guard<std::mutex> lock(impl_->m);
    return impl_->error;
}

const std::string& AppSession::workspace() const { return impl_->opt.workspace; }

bool AppSession::ready_for_stream() {
    auto* s = session();
    // A stream can still open on its own when the workspace failed to open.
    if (!s) return !opening() && !open_error().empty();
    auto& ring = s->events();
    auto& job = impl_->stream_wait_job;
    auto& cursor = impl_->stream_cursor;
    if (job) {
        const auto updates = ring.read(cursor, {{cb::EventKind::job}, {}, job}, cb::EventRing::kCapacity);
        cursor = updates.cursor;
        if (!updates.lost && std::none_of(updates.events.begin(), updates.events.end(),
                                          [](const cb::Event& e) { return e.end != nullptr; })) return false;
    }
    // On the first request, a job end or a gap, include jobs that the drain admitted
    // in the meantime. Only command jobs have a command owner.
    const auto current = ring.snapshot({{cb::EventKind::job}, {}});
    cursor = current.cursor;
    for (const auto& e : current.events) {
        if (!e.owner || e.end) continue;
        job = e.fields.at("job").get<uint64_t>();
        return false;
    }
    job = 0;
    return true;
}

bool AppSession::has_command_jobs() const {
    auto* s = impl_->ready_session();
    return s && s->has_command_jobs();
}

bool AppSession::script_running() const { return impl_->script_on.load(); }

void AppSession::set_panel_renderer(std::shared_ptr<PanelRenderSeam> renderer) {
    std::shared_ptr<PanelRenderSeam> previous;
    {
        std::lock_guard<std::mutex> lock(impl_->renderer_m);
        if (impl_->renderer == renderer) return;
        previous = std::move(impl_->renderer);
        impl_->renderer = std::move(renderer);
    }
    if (previous) previous->unbind();
}

void AppSession::set_camera_seam(CameraSeam seam) {
    std::lock_guard<std::mutex> lock(impl_->renderer_m);
    impl_->camera_seam = std::move(seam);
}

void AppSession::set_run_link(caliper_live::RunLink* link) { impl_->run_ctl.set_link(link); }

void AppSession::submit_run_control(const std::string& op, const std::string& name, const caliper_net::Json& value,
                                    std::uint32_t count, bool drag) {
    auto request = caliper_api::run_control_request(op, name, value, count);
    request.origin = "ui";
    auto call = caliper_api::request_invocation(std::move(request));
    Impl::RunBarControl control{op, name, impl_->run_ctl.control_session(), std::move(call.invocation), {}};
    if (!call.refused.empty()) {
        // The refusal is the answer that an API client receives. The bar shows its reason.
        const json answer = parse_object(call.refused);
        const json error = answer.is_object() ? answer.value("error", json::object()) : json::object();
        impl_->refuse_run_control(control, error.value("message", std::string("The request is not valid.")));
        return;
    }
    control.invocation.parameter_drag = drag;
    control.invocation.control_attachment = control.attachment;
    if (auto* s = session()) {
        impl_->send_run_control(*s, std::move(control));
        return;
    }
    open_for_action();
    if (opening()) {
        impl_->opening_controls.push_back(std::move(control));
        return;
    }
    const std::string why = impl_->open_failure();
    impl_->refuse_run_control(control, why.empty() ? std::string("The workspace is not open.") : why);
}

std::function<void(const std::string&, const std::string&, const caliper_net::Json&, std::uint32_t, bool)>
AppSession::run_bar_submit() {
    return [this](const auto& op, const auto& name, const auto& value, std::uint32_t count, bool drag) {
        submit_run_control(op, name, value, count, drag);
    };
}

caliper_builder::RunControl* AppSession::run_control() { return &impl_->run_ctl; }

void AppSession::set_model_runner(caliper_builder::ModelRunner* runner) {
    impl_->runner.store(runner, std::memory_order_release);
    impl_->run_ctl.set_model_runner(runner);
    std::lock_guard<std::mutex> lock(impl_->m);
    if (impl_->session) impl_->session->set_model_runner(runner);
}

void AppSession::set_program_host(caliper_builder::ProgramHost* host) {
    impl_->program_host.store(host);
    std::lock_guard<std::mutex> lock(impl_->m);
    if (impl_->session && !impl_->restored) impl_->session->set_program_host(host);
}

void AppSession::set_draw_host(caliper_builder::DrawStatusHost* host) {
    impl_->draw_host.store(host);
    std::lock_guard<std::mutex> lock(impl_->m);
    if (impl_->session) impl_->session->set_draw_host(host);
}

uint64_t AppSession::journaled() const { return impl_->journaled.load(std::memory_order_acquire); }
uint64_t AppSession::piece_files_revision() const { return impl_->piece_files_revision.load(std::memory_order_acquire); }

uint64_t AppSession::blueprints_opened() const { return impl_->blueprints_opened.load(std::memory_order_acquire); }
uint64_t AppSession::agent_blueprints_opened() const {
    return impl_->agent_blueprints_opened.load(std::memory_order_acquire);
}
uint64_t AppSession::documents_opened() const { return impl_->documents_opened.load(std::memory_order_acquire); }

uint64_t AppSession::instruments_saved() const { return impl_->instruments_saved.load(std::memory_order_acquire); }

std::vector<AppSession::Applied> AppSession::take_applied() {
    std::lock_guard<std::mutex> lock(impl_->lines_m);
    std::vector<Applied> out;
    out.swap(impl_->applied);
    return out;
}

std::shared_ptr<caliper_api::CommandGateway> AppSession::command_gateway() {
    Impl& im = *impl_;
    std::lock_guard<std::mutex> lock(im.m);
    if (!im.started || im.state == Impl::State::closed) return nullptr;
    if (!im.gateway) {
        im.gateway = std::make_shared<GatewayCore>();
        im.gateway->im = &im;
    }
    return std::make_shared<AppGateway>(im.gateway);
}

namespace {

// The words of a rule, as the notice and the Settings note name it.
std::string rule_words(const caliper_builder::AgentRule& r) {
    return r.command + " for " + (r.agent == "mcp" ? std::string(kMcpAgentsLabel) : r.agent);
}

// The notice's lines from one change, in the order of
// permission_notice(): the modes, the rules added, the rules removed. End
// and Revoke show only on a line that the file still holds.
std::vector<std::pair<std::string, std::string>> notice_lines(const caliper_builder::AgentPermissionsChange& c) {
    namespace cb = caliper_builder;
    auto who = [](cb::AgentPrincipal p) { return p == cb::AgentPrincipal::mcp ? kMcpAgentsLabel : kChatAgentLabel; };
    std::vector<std::pair<std::string, std::string>> out;
    for (std::size_t i = 0; i < c.modes.size(); ++i) {
        const cb::AgentPermissionsChange::Mode& m = c.modes[i];
        const bool held = i < c.modes_held.size() && c.modes_held[i];
        out.emplace_back(std::string(who(m.who)) + ": " + cb::agent_mode_label(m.after) + ", was " +
                             cb::agent_mode_label(m.before),
                         held && m.after == cb::AgentMode::allow_all ? "End" : "");
    }
    for (std::size_t i = 0; i < c.added.size(); ++i) {
        const cb::AgentRule& r = c.added[i];
        const bool held = i < c.added_held.size() && c.added_held[i];
        out.emplace_back(cb::rule_runs_code(r.command)
                             ? "Rule error: Always allow " + rule_words(r) + " never applies, because it " +
                                   (r.command.rfind("run.", 0) == 0  ? "starts a run"
                                    : r.command == "app.launch"      ? "can start native code"
                                                                     : "can run Python")
                             : "Always allow " + rule_words(r),
                         held ? kRevokeRule : "");
    }
    for (const cb::AgentRule& r : c.removed) out.emplace_back("Removed: Always allow " + rule_words(r), "");
    return out;
}

}  // namespace

std::string allow_all_status(const caliper_builder::FramePermissions& s) {
    namespace cb = caliper_builder;
    std::vector<std::string> on, kept;
    for (const auto& who : {std::pair<cb::AgentPrincipal, const char*>{cb::AgentPrincipal::chat, "side chat"},
                            std::pair<cb::AgentPrincipal, const char*>{cb::AgentPrincipal::mcp, kMcpAgentsLabel}}) {
        if (s.agent_mode(who.first) == cb::AgentMode::allow_all) on.push_back(who.second);
        else if (s.saved_agent_mode(who.first) == cb::AgentMode::allow_all) kept.push_back(who.second);
    }
    auto names = [](const std::vector<std::string>& v) { return v.size() == 2 ? v[0] + " and " + v[1] : v[0]; };
    std::string out;
    if (!on.empty()) out = "allow all for " + names(on);
    if (!kept.empty()) out += (out.empty() ? "" : "  \xc2\xb7  ") + ("allow all in the saved file for " + names(kept));
    return out;
}

std::string permission_save_note(const caliper_builder::FramePermissions& s) {
    namespace cb = caliper_builder;
    // The count and the first error only: the note is measured on each
    // frame, and a reload shows the next error at once after each fix.
    std::string errors;
    if (const auto& e = s.errors; e.count > 0) {
        errors = "The agent permissions file has " + std::to_string(e.count) + (e.count == 1 ? " error" : " errors") +
                 ", so it grants nothing until you fix them. First error: " + e.first;
        if (errors.back() != '.') errors += '.';
    }
    // Rules that the file holds for a command that can start code: no
    // error of the file, but none of them applies (permissions.h).
    if (const auto& code = s.code_rules; code.count > 0)
        errors += std::string(errors.empty() ? "" : " ") +
                  (code.count == 1 ? std::string("A rule of the agent permissions file has an error: ")
                                   : std::to_string(code.count) +
                                         " rules of the agent permissions file have an error. First: ") +
                  "Always allow " + rule_words(code.first) +
                  " never applies, because no rule lets a Python loader, a run start or an instrument library run "
                  "without a card. The other rules apply.";
    std::string save = s.save_error;
    if (!save.empty() && save.back() != '.') save += '.';
    // A mode in use that the file does not hold: after a failed save, and
    // also once a reload cleared the message of a save that errors refused.
    std::string kept;
    for (const auto& who : {std::pair<cb::AgentPrincipal, const char*>{cb::AgentPrincipal::chat, kChatAgentLabel},
                            std::pair<cb::AgentPrincipal, const char*>{cb::AgentPrincipal::mcp, kMcpAgentsLabel}}) {
        const cb::AgentMode saved = s.saved_agent_mode(who.first);
        if (saved != s.agent_mode(who.first))
            kept += std::string(" The file still says ") + cb::agent_mode_label(saved) + " for " + who.second +
                    ", which returns at the next launch.";
    }
    std::string out = errors;
    for (const std::string& part : {save, kept.empty() ? kept : kept.substr(1)})
        if (!part.empty()) out += (out.empty() ? "" : " ") + part;
    if (!save.empty() || !kept.empty()) out += " Choose the mode again to save it.";
    return out;
}

std::vector<std::pair<std::string, std::string>> permission_notice(const caliper_builder::FramePermissions& s) {
    return notice_lines(s.change);
}

caliper_builder::Error permission_notice_act(caliper_builder::Session& s, std::size_t line, const std::string& text) {
    namespace cb = caliper_builder;
    // The line is read again from the same change that the act uses, so that
    // a reload since the person's click never makes the button act on another line.
    const cb::AgentPermissionsChange c = s.permission_change();
    const std::vector<std::pair<std::string, std::string>> lines = notice_lines(c);
    if (line >= lines.size() || lines[line].first != text || lines[line].second.empty())
        return cb::Error(caliper_codes::kPermissionsChanged, "The notice no longer has this line with a button.");
    if (line < c.modes.size()) {
        // As the banner's End: Ask, or after a failed save the mode in use
        // saved again, never a looser one.
        const cb::AgentPrincipal who = c.modes[line].who;
        const cb::AgentMode now = s.agent_mode(who);
        return s.set_agent_mode(who, now == cb::AgentMode::allow_all ? cb::AgentMode::ask : now);
    }
    // Only a mode and an added rule have a button.
    return s.revoke_agent_rule(c.added.at(line - c.modes.size()));
}

#else  // !CALIPER_WITH_BUILDER

// Without the builder there is no session: a chosen workspace and a command
// script are reported once, and the rest does nothing.
struct AppSession::Impl {
    std::function<bool(const std::string&)> detach;
    std::function<bool(const std::string&)> stop_instrument;
    Options opt;
};

AppSession::AppSession(std::unique_ptr<AppSession>) : impl_(std::make_unique<Impl>()) {}
AppSession::~AppSession() = default;

void AppSession::start(Options options, Hooks hooks) {
    impl_->opt = std::move(options);
    impl_->detach = std::move(hooks.detach);
    impl_->stop_instrument = std::move(hooks.stop_instrument);
    if (!impl_->opt.chosen && impl_->opt.script.empty()) return;
    const std::string why = kNoBuilder;
    std::ostream& o = hooks.err ? *hooks.err : std::cerr;
    o << kSessionLogPrefix << "workspace not opened: " << impl_->opt.workspace << ": " << why << std::endl;
    if (hooks.log) hooks.log("workspace not opened", shown_path(impl_->opt.workspace), why);
}

void AppSession::frame() {}
void AppSession::request_detach(const std::string& attachment) {
    if (impl_->detach) impl_->detach(attachment);
}
void AppSession::request_instrument_stop(const std::string& id) {
    // This build has no command registry.
    if (impl_->stop_instrument) impl_->stop_instrument(id);
}
void AppSession::capture_drawn(bool, const std::vector<std::string>&) {}
void AppSession::capture_ready(uint32_t, uint32_t, std::vector<uint8_t>) {}
void AppSession::capture_failed(const std::string&) {}
void AppSession::begin_close(caliper_builder::End) {}
bool AppSession::closed() const { return true; }
void AppSession::close() {}
void AppSession::ensure_open() {}
void AppSession::open_for_action() {}
caliper_builder::Session* AppSession::wait_open(std::chrono::milliseconds) { return nullptr; }
caliper_builder::Session* AppSession::session() { return nullptr; }
bool AppSession::opening() const { return false; }
bool AppSession::restored_document() const { return false; }
std::string AppSession::open_error() const { return kNoBuilder; }
const std::string& AppSession::workspace() const { return impl_->opt.workspace; }
bool AppSession::has_command_jobs() const { return false; }
bool AppSession::script_running() const { return false; }
void AppSession::set_panel_renderer(std::shared_ptr<PanelRenderSeam>) {}
void AppSession::set_run_link(caliper_live::RunLink*) {}
void AppSession::submit_run_control(const std::string&, const std::string&, const caliper_net::Json&, std::uint32_t, bool) {}
std::function<void(const std::string&, const std::string&, const caliper_net::Json&, std::uint32_t, bool)>
AppSession::run_bar_submit() { return {}; }
caliper_builder::RunControl* AppSession::run_control() { return nullptr; }
void AppSession::set_model_runner(caliper_builder::ModelRunner*) {}
void AppSession::set_program_host(caliper_builder::ProgramHost*) {}
void AppSession::set_draw_host(caliper_builder::DrawStatusHost*) {}
uint64_t AppSession::journaled() const { return 0; }
uint64_t AppSession::piece_files_revision() const { return 0; }
uint64_t AppSession::blueprints_opened() const { return 0; }
uint64_t AppSession::agent_blueprints_opened() const { return 0; }
uint64_t AppSession::documents_opened() const { return 0; }
uint64_t AppSession::instruments_saved() const { return 0; }
std::vector<AppSession::Applied> AppSession::take_applied() { return {}; }
std::shared_ptr<caliper_api::CommandGateway> AppSession::command_gateway() { return nullptr; }

#endif

void AppSession::request_page(caliper_builder::AppPage page, std::function<void()> show) {
#if CALIPER_WITH_BUILDER
    if (auto* s = session()) {
        using Action = cb::Session::WindowAction;
        s->submit_window_action(page == cb::AppPage::Landing ? Action::home : Action::show, [show = std::move(show)] {
            show();
            return cb::Error{};
        });
        return;
    }
#else
    (void)page;
#endif
    show();
}

std::string AppSession::workspace_name() const {
    std::filesystem::path folder(workspace());
    if (!folder.has_filename()) folder = folder.parent_path();
    const std::string name = folder.filename().string();
    return name.empty() ? workspace() : name;
}

void gate_command_script(AppSession::Options* o, bool scripts_allowed, std::string* refused) {
    if (scripts_allowed || o->script.empty()) return;
    o->script.clear();
    o->results.clear();
    if (refused) *refused = std::string(caliper_env::kCommandScript) + " runs only in the hidden app (--hidden) and in caliper shot; ignored";
}

}  // namespace caliper_host
