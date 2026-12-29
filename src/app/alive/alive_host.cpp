#include "app/alive/alive_host.h"

#include "app/alive/alive_ui.h"
#include "runtime/catalog_providers/live_catalog.h"
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_attach.h"
#include "runtime/live/live_controls.h"
#include "runtime/live/live_views_state.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <caliper/live.h>
#include <core/blueprint/blueprint.h>
#include <core/blueprint/format.h>
#include <core/catalog/catalog.h>
#include <core/session/evaluation_scope.h>
#include <core/session/evaluation_frame.h>
#include <core/session/session.h>
#include <core/source_gate.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <utility>

#include "protocol/base/load_log.h"

namespace caliper_alive {

namespace {


std::string to_lower_ascii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

bool starts_with_sv(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

std::string launch_backend_label(const caliper_host::DeviceInfo* device, std::string_view renderer_name) {
    if (device) {
        switch (device->kind) {
            case CALIPER_DEV_METAL: return "MPS";
            case CALIPER_DEV_CUDA: return "CUDA";
            case CALIPER_DEV_CPU:
            default: break;
        }
    }
    const std::string lower = to_lower_ascii(renderer_name);
    if (lower == "metal" || lower == "mps") return "MPS";
    if (lower == "cuda") return "CUDA";
    return "CPU";
}

bool is_loopback_endpoint(std::string_view url) {
    const std::string hp = to_lower_ascii(extract_endpoint_host_port(url));
    if (hp.empty()) return true;
    return hp == "127.0.0.1" || starts_with_sv(hp, "127.0.0.1:") ||
           hp == "localhost" || starts_with_sv(hp, "localhost:") ||
           hp == "[::1]" || starts_with_sv(hp, "[::1]:") ||
           hp == "::1";
}

bool is_ended_run_state(std::string_view state) {
    return state == "finished" || state == "exited" || state == "failed" || state == "stopped" || state == "lost";
}

bool is_active_run_state(std::string_view state) {
    return state == "starting" || state == "running" || state == "stepping" || state == "paused" || state == "pausing";
}

struct RootLiveSource {
    std::vector<std::string> source_ids;
    std::string catalog_id;
    std::string wire_catalog_id;
    std::string evaluation_role;
    bool static_history_zero = false;
    bool is_on_demand = false;
};

std::string eval_lane_key_for_catalog(std::string_view wire_catalog_id, std::string_view catalog_id) {
    if (starts_with_sv(wire_catalog_id, caliper_builder::kOwnedEvalPrefix)) {
        return "owned:" + std::string(wire_catalog_id.substr(caliper_builder::kOwnedEvalPrefix.size()));
    }
    if (starts_with_sv(wire_catalog_id, caliper_builder::kOwnedSingleEvalPrefix)) {
        return "owned:" + std::string(wire_catalog_id.substr(caliper_builder::kOwnedSingleEvalPrefix.size()));
    }
    constexpr std::string_view kReplyDotPrefix = "live:eval.reply.";
    if (starts_with_sv(catalog_id, kReplyDotPrefix)) {
        return std::string(catalog_id.substr(kReplyDotPrefix.size()));
    }
    if (starts_with_sv(wire_catalog_id, kReplyDotPrefix)) {
        return std::string(wire_catalog_id.substr(kReplyDotPrefix.size()));
    }
    return std::string();
}

// Follows `from` chains from a binding string ("src_id" or "src_id.col") or direct
// catalog string ("live:...") to its root live catalog source.
std::optional<RootLiveSource> resolve_root_live_source(const caliper_builder::blueprint::Blueprint& bp,
                                                       std::string_view binding) {
    if (binding.empty()) return std::nullopt;
    if (starts_with_sv(binding, "live:")) {
        const std::string cat(binding);
        const bool on_demand =
            caliper::is_on_demand_catalog(cat) || caliper_builder::is_owned_evaluation_catalog(cat);
        return RootLiveSource{{}, cat, cat, {}, false, on_demand};
    }
    const std::size_t dot = binding.find('.');
    const std::string_view src_id = (dot == std::string_view::npos) ? binding : binding.substr(0, dot);
    const caliper_builder::blueprint::Source* src = bp.find_source(src_id);
    for (int hop = 0; src && hop < 64; ++hop) {
        if (src->catalog && starts_with_sv(*src->catalog, "live:")) {
            const bool is_static = src->history.has_value() && *src->history == 0;
            const std::string& cat = *src->catalog;
            const std::string wire_cat = bp.read_catalog(*src);
            const bool on_demand =
                caliper::is_on_demand_catalog(cat) || caliper_builder::is_owned_evaluation_catalog(wire_cat);
            std::vector<std::string> ids;
            if (!src->id.empty()) ids.push_back(src->id);
            return RootLiveSource{std::move(ids), cat, wire_cat, src->evaluation_role, is_static, on_demand};
        }
        if (!src->from) break;
        src = bp.find_source(*src->from);
    }
    return std::nullopt;
}

std::vector<RootLiveSource> collect_panel_live_sources(const caliper_builder::blueprint::Blueprint& bp,
                                                       const caliper_builder::blueprint::Panel& panel) {
    std::vector<RootLiveSource> out;
    std::map<std::pair<std::string, std::string>, std::size_t> seen;

    auto add_binding = [&](std::string_view binding) {
        auto resolved = resolve_root_live_source(bp, binding);
        if (!resolved) return;
        const auto key = std::make_pair(resolved->wire_catalog_id, resolved->evaluation_role);
        const auto it = seen.find(key);
        if (it == seen.end()) {
            seen.emplace(key, out.size());
            out.push_back(std::move(*resolved));
        } else {
            RootLiveSource& existing = out[it->second];
            if (!resolved->static_history_zero) {
                existing.static_history_zero = false;
            }
            if (resolved->is_on_demand) {
                existing.is_on_demand = true;
            }
            for (const std::string& sid : resolved->source_ids) {
                if (std::find(existing.source_ids.begin(), existing.source_ids.end(), sid) ==
                    existing.source_ids.end()) {
                    existing.source_ids.push_back(sid);
                }
            }
        }
    };

    for (const auto& [slot, val] : panel.bind) {
        (void)slot;
        for (const std::string& b : val.bindings) {
            add_binding(b);
        }
    }
    for (const auto& ent : panel.entities) {
        if (ent.source) add_binding(*ent.source);
    }
    return out;
}

std::vector<std::string> extract_blueprint_live_sources(const caliper_builder::blueprint::Blueprint& bp) {
    std::set<std::string> dynamic_keys;
    std::set<std::string> all_keys;
    for (const auto& src : bp.sources) {
        if (src.catalog && starts_with_sv(*src.catalog, "live:")) {
            const std::string catalog = bp.read_catalog(src);
            all_keys.insert(catalog);
            if (!src.history.has_value() || *src.history != 0) {
                dynamic_keys.insert(catalog);
            }
        }
    }
    for (const auto& panel : bp.panels) {
        for (const auto& [slot, val] : panel.bind) {
            (void)slot;
            for (const std::string& b : val.bindings) {
                if (starts_with_sv(b, "live:")) {
                    all_keys.insert(b);
                    dynamic_keys.insert(b);
                }
            }
        }
    }
    const auto& chosen = dynamic_keys.empty() ? all_keys : dynamic_keys;
    return std::vector<std::string>(chosen.begin(), chosen.end());
}

}  // namespace

std::int64_t now_steady_ns() {
    return caliper_load::now();
}

std::int64_t now_wall_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

AliveHost::~AliveHost() {
    if (detail::panel_header_freshness_slot() == &AliveHost::query_singleton_panel_freshness) {
        set_panel_header_freshness_fn(nullptr);
    }
}

std::optional<PanelHeaderFreshness> AliveHost::query_singleton_panel_freshness(std::string_view panel_id) {
    return alive_host().panel_header_freshness(panel_id);
}

void AliveHost::reset() {
    if (detail::panel_header_freshness_slot() == &AliveHost::query_singleton_panel_freshness) {
        set_panel_header_freshness_fn(nullptr);
    }
    has_synced_ = false;
    build_mode_ = false;
    launch_control_baseline_.reset();
    prev_attached_ = false;
    saw_producer_alive_in_session_ = false;
    disconnected_in_session_ = false;
    last_steady_now_ns_ = 0;
    last_wall_now_ns_ = 0;
    last_workspace_dir_.clear();
    last_managed_run_id_.clear();
    last_live_session_.clear();

    heartbeat_.reset();
    heartbeat_in_ = {};
    heartbeat_snap_ = {};
    connection_pill_ = {};
    freshness_.clear();
    run_ctx_ = {};
    tabs_.clear();
    presence_ = {};
    launch_log_.reset("MPS");
    view_stamps_.clear();
    series_history_updates_.clear();
    eval_watches_.clear();
    bound_panels_.clear();
    late_sources_.clear();
    late_panels_.clear();
    tab_source_cache_.clear();
    bound_tab_sources_.clear();
}

std::vector<std::string> AliveHost::cached_live_sources_for_blueprint(const AliveTabSpec& tab,
                                                                    const std::string& workspace) {
    std::error_code ec;
    const auto ftime = std::filesystem::last_write_time(std::filesystem::u8path(tab.blueprint_path), ec);
    if (ec) return {};
    const auto ticks = static_cast<std::uint64_t>(ftime.time_since_epoch().count());

    const auto key = std::make_tuple(tab.blueprint_path, workspace, tab.tab_id);
    const auto it = tab_source_cache_.find(key);
    if (it != tab_source_cache_.end() && it->second.has_mtime && it->second.mtime_ticks == ticks) {
        return it->second.live_sources;
    }

    CachedTabSources entry;
    entry.has_mtime = true;
    entry.mtime_ticks = ticks;

    std::ifstream file(std::filesystem::u8path(tab.blueprint_path), std::ios::binary);
    if (file.is_open()) {
        std::ostringstream ss;
        ss << file.rdbuf();
        auto parsed = caliper_builder::blueprint::parse_toml(ss.str());
        if (parsed.ok()) {
            if (!workspace.empty())
                caliper_builder::scope_evaluation_sources(parsed.blueprint, workspace, tab.tab_id, 0);
            entry.live_sources = extract_blueprint_live_sources(parsed.blueprint);
        }
    }

    // A larger cache avoids more blueprint reads but retains more source lists.
    constexpr std::size_t kTabSourceCacheThresholdEntries = 256;
    if (tab_source_cache_.size() > kTabSourceCacheThresholdEntries) {
        tab_source_cache_.clear();
    }
    const auto res = tab_source_cache_.insert_or_assign(key, std::move(entry));
    return res.first->second.live_sources;
}

void AliveHostFrameInput::read_network_attachment(CaliperCore* core) {
    const auto* net = dynamic_cast<const caliper_live::NetSource*>(caliper_live_stream(core));
    if (net) {
        net_attachment = net->attachment_state();
        net_problem = net->problem();
    } else {
        net_attachment.reset();
        net_problem.clear();
    }
}

void AliveHost::sync(const AliveHostFrameInput& in) {
    const std::int64_t steady_now = in.steady_now_ns > 0 ? in.steady_now_ns : now_steady_ns();
    const std::int64_t wall_now =
        (in.wall_now_ns != 0 && in.wall_now_ns != kStampAbsent) ? in.wall_now_ns : now_wall_ns();
    last_steady_now_ns_ = steady_now;
    last_wall_now_ns_ = wall_now;
    has_synced_ = true;
    build_mode_ = in.build_mode;

    const std::string backend_label = launch_backend_label(in.device, in.renderer_name);

    // 1. Gather live stream attachment, controls, step, and view statuses.
    bool attached = in.attached;
    bool producer_alive = in.producer_alive;
    bool pending_attachment = in.live_pending;
    std::string live_session = in.live_session;
    std::string run_state = in.live_run_state;
    bool has_step = in.live_step.has_value();
    std::int64_t step = in.live_step.value_or(0);
    // The step of the last control report alone. A launch and an evaluation count from the reports of the script.
    std::optional<std::int64_t> control_step = in.live ? std::nullopt : in.live_step;
    CaliperCore* core = nullptr;
    const bool is_network = !in.live_url.empty();
    bool reported_views = !in.live_views.empty();

    if (in.live) {
        attached = in.live->attached();
        const auto& st = in.live->status();
        producer_alive = attached && st.alive;
        pending_attachment = attached && st.pending;
        live_session = attached ? st.session : std::string();
        core = attached ? in.live->core() : nullptr;
        reported_views = st.updates > 0 || st.views > 0;

        const caliper_live::RunControls* rc = attached ? in.live->controls() : nullptr;
        if (rc && rc->have()) {
            const auto& ctl = rc->state();
            run_state = ctl.run_state;
            if (ctl.has_step) {
                constexpr std::uint64_t kMaxSigned =
                    static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
                control_step = ctl.step > kMaxSigned ? std::numeric_limits<std::int64_t>::max()
                                                     : static_cast<std::int64_t>(ctl.step);
            }
        }
    }

    using NetAttachment = caliper_live::NetSource::AttachmentState;
    if (in.net_attachment) {
        pending_attachment = *in.net_attachment == NetAttachment::pending;
        producer_alive = attached && *in.net_attachment == NetAttachment::attached;
    }
    // Transport liveness can precede the first network producer attachment.
    if (is_network && pending_attachment) producer_alive = false;
    if ((run_state.empty() || run_state == "none") && attached) {
        if (producer_alive && !pending_attachment && reported_views) {
            run_state = "running";
        } else if (in.live && !is_network) {
            if (pending_attachment) run_state = "starting";
            else if (!producer_alive) run_state = in.live->status().lost ? "lost" : "finished";
        }
    }

    bool run_state_from_managed = false;
    if ((run_state.empty() || run_state == "none") && !in.managed_run_state.empty()) {
        run_state = in.managed_run_state;
        run_state_from_managed = true;
    }

    // Collect live view telemetry either from CaliperCore or from headless test input.
    std::vector<ObservedLiveView> live_views;
    if (core) {
        caliper_live::Source* src = caliper_live_stream(core);
        for (int i = 0;; ++i) {
            CaliperLiveViewStatus vs{};
            vs.struct_size = sizeof(vs);
            if (!caliper_core_live_view_status(core, i, &vs)) break;
            if (!vs.name || !vs.name[0]) continue;
            ObservedLiveView obs;
            obs.name = vs.name;
            if (const auto data = in.copies ? in.copies->received(obs.name) : std::nullopt) {
                obs.updates = data->count;
                obs.step = data->step.value_or(kStampAbsent);
            }
            obs.client_dropped = vs.client_dropped;
            if (src) {
                const uint64_t vkey = caliper_live_view_key(core, vs.name);
                if (vkey != 0) {
                    obs.snapshot_loss = src->last_snapshot_loss(vkey);
                }
            }
            live_views.push_back(std::move(obs));
        }
    } else if (!in.live) {
        live_views = in.live_views;
    }

    // 2. Launch epoch detection, M27 launch.tsv polling, and GPU program counts.
    auto begin_new_run_epoch = [&](bool start_launch_log) {
        if (start_launch_log) {
            launch_log_.note_launch_started(steady_now, backend_label);
            launch_control_baseline_.reset();
        }
        saw_producer_alive_in_session_ = false;
        disconnected_in_session_ = false;
        freshness_.clear();
        tabs_.reset_run_epoch();
        view_stamps_.clear();
        series_history_updates_.clear();
        eval_watches_.clear();
        bound_panels_.clear();
    };

    const bool workspace_changed = !last_workspace_dir_.empty() && !in.workspace_dir.empty() &&
        in.workspace_dir != last_workspace_dir_;
    if (workspace_changed) {
        // Run IDs and first-step progress belong to the workspace that launched them.
        launch_log_.reset(backend_label);
        launch_control_baseline_.reset();
        last_managed_run_id_.clear();
    }

    const bool is_local_managed =
        (!in.managed_run_id.empty() || in.app_launch_without_child) &&
        (in.live_url.empty() || is_loopback_endpoint(in.live_url));
    const bool is_remote_stream = is_network && !is_local_managed;

    const bool settled_without_child = !is_remote_stream && in.app_launch_without_child.has_value();
    if (settled_without_child && !in.app_launch_without_child->empty()) {
        launch_log_.note_launch_started(steady_now, backend_label);
        launch_control_baseline_.reset();
        launch_log_.note_launch_ended(steady_now, *in.app_launch_without_child);
    }

    std::string eff_managed_id = settled_without_child ? std::string() : in.managed_run_id;
    std::string eff_managed_state = settled_without_child ? std::string() : in.managed_run_state;
    std::string eff_load_log_path = settled_without_child ? std::string() : in.load_log_path;

    if (is_remote_stream) {
        const bool leaving_local_run = launch_log_.has_launch() || !last_managed_run_id_.empty();
        if (launch_log_.has_launch()) {
            launch_log_.reset();
        }
        launch_control_baseline_.reset();
        last_managed_run_id_.clear();
        eff_managed_id.clear();
        eff_managed_state.clear();
        eff_load_log_path.clear();
        if (run_state_from_managed) {
            run_state.clear();
        }
        if (leaving_local_run && !producer_alive) {
            saw_producer_alive_in_session_ = false;
            disconnected_in_session_ = false;
        }
    }

    if (!is_remote_stream && eff_managed_state == "starting" && !producer_alive) {
        has_step = false;
        step = 0;
        if (is_ended_run_state(run_state)) {
            run_state.clear();
        }
    } else if (settled_without_child && (run_state == in.managed_run_state)) {
        run_state.clear();
    }

    if (workspace_changed && !settled_without_child) {
        if (eff_managed_id.empty() && !attached) {
            saw_producer_alive_in_session_ = false;
            disconnected_in_session_ = false;
            freshness_.clear();
            tabs_.clear();
            bound_tab_sources_.clear();
            view_stamps_.clear();
            series_history_updates_.clear();
            eval_watches_.clear();
            bound_panels_.clear();
        }
    }
    if (!in.workspace_dir.empty()) {
        last_workspace_dir_ = in.workspace_dir;
    }

    const bool managed_starting_or_live = is_active_run_state(eff_managed_state);
    if (!is_remote_stream && !eff_managed_id.empty() && eff_managed_id != last_managed_run_id_) {
        last_managed_run_id_ = eff_managed_id;
        if (managed_starting_or_live || in.app_launch_owns_managed_run) {
            begin_new_run_epoch(/*start_launch_log=*/true);
        }
    }

    if (attached && !live_session.empty() && live_session != last_live_session_) {
        const bool had_prev = !last_live_session_.empty();
        last_live_session_ = live_session;
        launch_control_baseline_.reset();
        if (had_prev) begin_new_run_epoch(/*start_launch_log=*/false);
    } else if (!attached) {
        if (prev_attached_) begin_new_run_epoch(/*start_launch_log=*/false);
        last_live_session_.clear();
        launch_control_baseline_.reset();
    }
    prev_attached_ = attached;
    if (attached && saw_producer_alive_in_session_ && !producer_alive) {
        disconnected_in_session_ = true;
    } else if (attached && producer_alive) {
        if (disconnected_in_session_) {
            disconnected_in_session_ = false;
            launch_control_baseline_.reset();
            freshness_.clear();
            view_stamps_.clear();
            series_history_updates_.clear();
            eval_watches_.clear();
            bound_panels_.clear();
        }
        saw_producer_alive_in_session_ = true;
    }

    if (!is_remote_stream && !eff_load_log_path.empty() &&
        !launch_log_.first_step_arrived() && !launch_log_.ended() &&
        (launch_log_.has_launch() || managed_starting_or_live)) {
        launch_log_.poll_load_log_file(eff_load_log_path, steady_now);
    }

    const bool current_producer = !eff_managed_id.empty() ? eff_managed_id == in.attached_managed_run_id
        : in.attached_managed_run_id.empty();
    int gpu_installed = 0;
    int gpu_total = 0;
    for (const auto& ps : in.program_statuses) {
        if (ps.state == "waiting" || ps.state == "compiled" || ps.state == "running") {
            ++gpu_total;
            if (ps.state == "compiled" || ps.state == "running") {
                ++gpu_installed;
            }
        }
    }
    if (!is_remote_stream && (!in.live || (attached && current_producer)) && gpu_total > 0 &&
        launch_log_.has_launch() && !launch_log_.first_step_arrived() && !launch_log_.ended()) {
        launch_log_.set_gpu_program_counts(gpu_installed, gpu_total, steady_now);
    }

    // An initial snapshot or control report can carry a checkpoint's starting step.
    if (!is_remote_stream && current_producer && attached && producer_alive && control_step &&
        launch_log_.has_launch() && !launch_log_.first_step_arrived() && !launch_log_.ended()) {
        if (launch_control_baseline_ && *control_step > *launch_control_baseline_) {
            launch_log_.note_first_step_arrived(steady_now, *control_step);
        } else if (!launch_control_baseline_) {
            launch_control_baseline_ = control_step;
        }
    }

    // 3. Status-bar Heartbeat and Connection Pill.
    const bool managed_starting = (eff_managed_state == "starting");
    const bool managed_ended = is_ended_run_state(eff_managed_state);
    if (managed_ended && !eff_managed_id.empty()) {
        launch_log_.note_launch_ended(steady_now, in.managed_run_error.empty()
            ? std::string("Run ") + eff_managed_state + " before the first step."
            : in.managed_run_error);
        if (!producer_alive || current_producer) run_state = eff_managed_state;
    }
    const bool source_reconnecting = in.net_attachment == NetAttachment::reconnecting;
    const bool explicit_terminal = is_ended_run_state(run_state);
    const bool initial_remote_connect = is_remote_stream && attached && pending_attachment &&
        !saw_producer_alive_in_session_ && !explicit_terminal;
    const bool initial_launch_in_progress = initial_remote_connect ||
        (!saw_producer_alive_in_session_ && !source_reconnecting &&
         (managed_starting ||
          (launch_log_.has_launch() && !launch_log_.first_step_arrived() && !launch_log_.ended())));
    const bool net_reconnecting =
        is_network && attached && !producer_alive &&
        (source_reconnecting ||
         (pending_attachment && !managed_ended && !explicit_terminal && !initial_launch_in_progress));
    // Infer a terminal state only after the network retry route has been checked.
    if (is_network && attached && !producer_alive && !pending_attachment && !net_reconnecting &&
        (in.net_attachment == NetAttachment::ended || saw_producer_alive_in_session_) &&
        (run_state.empty() || run_state == "none")) {
        run_state = "finished";
    }
    const bool awaiting_first_step_launch =
        launch_log_.has_launch() && !launch_log_.first_step_arrived() && !launch_log_.ended() &&
        !managed_ended && !net_reconnecting;
    const bool launch_active =
        !settled_without_child && !launch_log_.ended() && !managed_ended && !net_reconnecting &&
        !(is_network && explicit_terminal) &&
        (initial_remote_connect ||
         ((!has_step || awaiting_first_step_launch) &&
          (managed_starting || awaiting_first_step_launch ||
           (attached && pending_attachment && !producer_alive))));

    HeartbeatInput hb;
    // A control report describes training. A retry describes the connection that carried it.
    hb.run_state = (net_reconnecting || run_state.empty()) ? std::string("none") : run_state;
    hb.attached = attached;
    hb.producer_alive = producer_alive;
    hb.has_step = has_step;
    hb.step = step;
    hb.rate = in.live_rate;
    hb.now_ns = steady_now;
    hb.launch_active = launch_active;
    hb.launch_stage = launch_active ? launch_log_.active_stage_label() : std::string();
    heartbeat_in_ = std::move(hb);

    const bool conn_ended =
        !producer_alive && !launch_active && !net_reconnecting &&
        (managed_ended || (is_network && explicit_terminal) ||
         (attached && !pending_attachment));
    ConnectionInput ci;
    if (!is_remote_stream && in.device) {
        ci = connection_from_host_device(*in.device,
                                         attached,
                                         is_network,
                                         is_local_managed,
                                         producer_alive,
                                         pending_attachment,
                                         conn_ended,
                                         in.net_problem,
                                         launch_active,
                                         in.live_url);
    } else {
        // Remote streams carry no producer device or backend metadata; do not
        // substitute local viewer hardware or rename the connection label.
        if (!is_remote_stream) {
            ci.backend_name = in.renderer_name;
        }
        ci.attached = attached;
        ci.is_network_stream = is_network;
        ci.is_local_managed_run = is_local_managed;
        ci.producer_alive = producer_alive;
        ci.pending = pending_attachment;
        ci.ended = conn_ended;
        ci.starting = launch_active;
        ci.endpoint = in.live_url;
        ci.problem = in.net_problem;
    }
    ci.lost = conn_ended && in.live && in.live->status().lost;
    connection_pill_ = evaluate_connection_pill(ci);

    // 4. Tab bindings, live view stamps, freshness, and #351 snapshot loss.
    std::string tab_workspace;
    if (in.session) {
        tab_workspace = in.session->workspace();
    } else if (!in.tabs.empty() && !in.workspace_dir.empty()) {
        // The session's store uses a canonical workspace even while the worker is busy.
        std::error_code ec;
        tab_workspace = std::filesystem::canonical(std::filesystem::u8path(in.workspace_dir), ec).u8string();
    }
    for (const auto& tab : in.tabs) {
        if (tab.tab_id.empty() || tab.blueprint_path.empty()) continue;
        std::vector<std::string> live_srcs = cached_live_sources_for_blueprint(tab, tab_workspace);
        const auto bit = bound_tab_sources_.find(tab.tab_id);
        if (bit == bound_tab_sources_.end() || bit->second != live_srcs) {
            bound_tab_sources_[tab.tab_id] = live_srcs;
            tabs_.bind_tab_sources(tab.tab_id, std::move(live_srcs));
        }
    }

    run_ctx_.run_running = (run_state == "running" || run_state == "stepping") && producer_alive;
    run_ctx_.run_paused = (run_state == "paused" || run_state == "pausing");
    run_ctx_.run_step = has_step ? std::optional<std::int64_t>(step) : std::nullopt;
    run_ctx_.checkpoint_step = control_step;
    freshness_.set_run_paused(run_ctx_.run_paused, wall_now);

    for (const auto& obs : live_views) {
        if (obs.name.empty()) continue;
        const std::string key = "live:" + obs.name;

        ObservedViewStamp& rec = view_stamps_[key];
        const std::uint64_t prev_updates = rec.updates;
        const bool updates_changed = obs.updates > 0 && obs.updates != rec.updates;
        const bool step_advanced =
            obs.step != kStampAbsent && (rec.step == kStampAbsent || obs.step > rec.step);
        const bool step_reset_on_update =
            updates_changed && obs.step != kStampAbsent && rec.step != kStampAbsent && obs.step < rec.step;
        if (updates_changed || step_advanced || step_reset_on_update) {
            std::uint64_t updates_delta = 1;
            if (obs.updates > 0) {
                if (prev_updates > 0 && obs.updates > prev_updates) {
                    updates_delta = obs.updates - prev_updates;
                }
                rec.updates = obs.updates;
            }
            if (obs.step != kStampAbsent) {
                if (rec.step == kStampAbsent || obs.step >= rec.step || step_reset_on_update) {
                    rec.step = obs.step;
                }
            } else if (has_step) {
                if (rec.step == kStampAbsent || step >= rec.step) {
                    rec.step = step;
                }
            }
            rec.wall_ns = wall_now;
            if (rec.step != kStampAbsent || rec.wall_ns != kStampAbsent) {
                freshness_.observe_stamp(key, ViewStamp{rec.step, rec.wall_ns}, wall_now, updates_delta);
            }
        }

        if (obs.updates > 0) {
            tabs_.observe_source_revision(key, obs.updates);
        }

        // The loss carries a wire sequence. The step of a later view is not the lost step.
        if (obs.snapshot_loss.has_value()) {
            tabs_.observe_source_loss(
                loss_report_from_snapshot_loss(key, *obs.snapshot_loss, obs.client_dropped));
        } else if (obs.client_dropped > 0) {
            SourceLossReport report;
            report.source_key = key;
            report.dropped_count = obs.client_dropped;
            tabs_.observe_source_loss(report);
        }
    }

    // Feed exact per-sample step stamps for live series views so update rhythm estimation
    // stays exact even when multiple training steps coalesce between UI render frames.
    if (core && core->live_views) {
        if (caliper_live::Source* src = caliper_live_stream(core)) {
            for (const auto& v : core->live_views->views) {
                if (!v || v->kind != CALIPER_LIVE_KIND_SERIES || v->name.empty() || v->numeric.samples().empty()) {
                    continue;
                }
                std::uint64_t& last_seen_updates = series_history_updates_[v->name];
                if (v->updates == 0 || v->updates == last_seen_updates) continue;
                last_seen_updates = v->updates;

                const std::size_t total = v->numeric.samples().size();
                const std::size_t want = std::min<std::size_t>(total, kVictoriaMetricsIntervalWindow + 1);
                const std::uint64_t tail_first = v->numeric.start() + static_cast<std::uint64_t>(total - want);
                std::vector<std::int64_t> tail_steps;
                if (src->series_steps(v->name, tail_first, want, &tail_steps)) {
                    freshness_.observe_step_history("live:" + v->name, tail_steps);
                }
            }
        }
    }

    // What the page of the browser session shows of a late source, for the panels of the last published frame. The app
    // window evaluates its own panels in each draw.
    late_panels_.clear();
    std::map<std::string, LateSource> late;
    if (in.browser_page)
        for (const BoundPanel& panel : bound_panels_) {
            const ViewFreshness vf = freshness_.evaluate(panel.key, wall_now, run_ctx_);
            if (!vf.is_behind || vf.step == kStampAbsent || vf.arrived_ns == kStampAbsent) continue;
            // The distance between the two clocks moves a little in each frame, and each new value is a new version
            // of the page. Thus data that arrived at one time keeps the first value.
            LateSource& source = late[panel.key];
            if (const auto before = late_sources_.find(panel.key);
                before != late_sources_.end() && before->second.arrived_ns == vf.arrived_ns)
                source = before->second;
            else
                source = {vf.arrived_ns, std::chrono::steady_clock::now() - std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::nanoseconds(std::max<std::int64_t>(0, wall_now - vf.arrived_ns)))};
            late_panels_[panel.instrument][panel.panel] = {vf.step, source.arrived};
        }
    late_sources_ = std::move(late);
}

void AliveHost::show(const ShownFrameInput& in) {
    const auto frame = in.session ? in.session->window_frame() : nullptr;
    const bool attached = heartbeat_in_.attached;
    const std::int64_t wall_now = last_wall_now_ns_;
    const auto control_step = run_ctx_.checkpoint_step;
    if (heartbeat_in_.has_step && in.live_step) run_ctx_.run_step = heartbeat_in_.step = *in.live_step;
    heartbeat_snap_ = heartbeat_.update(heartbeat_in_);

    // Whether the kept steps are those of the attached run.
    bool history_matches_current_run = false;
    if (frame && attached) {
        const std::string live_session = in.live ? in.live->status().session : in.live_session;
        const auto& history = *frame->graph;
        const auto attached_run = !in.attached_managed_run_id.empty() ? in.attached_managed_run_id
            : !in.live_url.empty() ? caliper_live::stream_run(in.live_url, live_session) : live_session;
        // The name of a run has its session or its managed run, thus the steps of an earlier run do not count.
        history_matches_current_run = !attached_run.empty() && history.run == attached_run;
    }

    // Map open blueprint panels to their bound live source rhythms and stamps.
    const caliper_live::RunControls* live_rc = (in.live && attached) ? in.live->controls() : nullptr;
    auto query_eval_in_flight = [&](const std::string& eval_key) -> const caliper_live::RunControls::EvalDispatch* {
        if (live_rc) {
            return live_rc->eval_in_flight_request(eval_key);
        }
        if (!in.live) {
            const auto fit = in.in_flight_eval_requests.find(eval_key);
            if (fit != in.in_flight_eval_requests.end()) return &fit->second;
        }
        return nullptr;
    };

    std::map<std::string, std::int64_t> program_every_map;
    for (const auto& ps : in.program_statuses) {
        if (ps.id.empty()) continue;
        std::int64_t ev = 1;
        if (ps.every_min.has_value() && *ps.every_min > 0) {
            ev = std::max<std::int64_t>(ev, static_cast<std::int64_t>(*ps.every_min));
        }
        if (ps.every.has_value() && *ps.every > 0) {
            ev = std::max<std::int64_t>(ev, static_cast<std::int64_t>(*ps.every));
        }
        const std::string pkey =
            "live:program." + (frame && frame->blueprint ? frame->blueprint->resolved.script_id(ps.id) : ps.id);
        program_every_map[pkey] = std::max<std::int64_t>(program_every_map[pkey], ev);
    }

    // The pages that a window shows: the one of the app window, and those that only browser windows show. A panel of the
    // app window is bound by its ID, and a panel of another page by its instrument and its ID. One source has one record
    // for all of them, and each page has its own cursor and its own evaluations.
    struct BoundPage {
        const caliper_builder::PageBlueprint& page;
        const caliper_builder::EvaluationFrame* evaluations;
        bool live_cursor;
        std::string prefix;
    };
    std::vector<BoundPage> pages;
    if (attached && frame) {
        if (frame->blueprint)
            pages.push_back({*frame->blueprint, frame->graph->evaluations.get(), frame->graph->cursor.live, {}});
        for (const auto& [id, shown] : frame->pages)
            if (shown.blueprint)
                pages.push_back({*shown.blueprint, shown.evaluations.get(), shown.frame->cursor.live, "page:" + id + "/"});
    }
    const std::vector<BoundPanel> bound_before = std::exchange(bound_panels_, {});
    for (const BoundPage& shown : pages)
        for (const auto& panel : shown.page.resolved.panels)
            if (!panel.id.empty()) bound_panels_.push_back({shown.prefix + panel.id, shown.page.instrument, panel.id});
    for (const BoundPanel& before : bound_before)
        if (std::none_of(bound_panels_.begin(), bound_panels_.end(), [&](const auto& now) { return now.key == before.key; }))
            freshness_.bind_panel_sources(before.key, {});

    for (const BoundPage& shown : pages) {
        const bool app_window = shown.prefix.empty();
        const auto& history = *frame->graph;
        const auto& bp = shown.page.resolved;
        for (const auto& prog : bp.programs) {
            if (prog.id.empty() || caliper_builder::blueprint::is_piece_instance(prog)) continue;
            const std::string pkey = "live:program." + bp.script_id(prog.id);
            const std::int64_t bp_ev = static_cast<std::int64_t>(prog.limits.every_or_default());
            program_every_map[pkey] = std::max<std::int64_t>(1, std::max(program_every_map[pkey], bp_ev));
        }

        for (const auto& panel : bp.panels) {
            const auto root_sources = collect_panel_live_sources(bp, panel);
            if (root_sources.empty()) {
                freshness_.bind_panel_sources(shown.prefix + panel.id, {});
                continue;
            }

            bool has_dynamic_source = false;
            for (const auto& rs : root_sources) {
                if (!rs.static_history_zero) {
                    has_dynamic_source = true;
                    break;
                }
            }

            std::vector<std::string> panel_source_keys;
            panel_source_keys.reserve(root_sources.size());
            for (const auto& rs : root_sources) {
                if (has_dynamic_source && rs.static_history_zero) continue;

                // Roles in one owned frame can have different request eligibility.
                const bool scoped = !rs.evaluation_role.empty();
                const std::string source_key =
                    scoped ? "owned:" + rs.wire_catalog_id + "/" + rs.evaluation_role : rs.wire_catalog_id;
                SourceRhythm rhythm;
                if (rs.is_on_demand) {
                    rhythm.kind = SourceUpdateKind::on_demand;
                    rhythm.declared_every = 1;
                    const std::string eval_key = eval_lane_key_for_catalog(rs.wire_catalog_id, rs.catalog_id);
                    const auto* flight = query_eval_in_flight(eval_key);
                    if (!flight || !flight->id) {
                        eval_watches_.erase(eval_key);
                    } else {
                        EvalRequestWatch& watch = eval_watches_[eval_key];
                        if (watch.request_id != flight->id) {
                            watch.request_id = flight->id;
                            watch.requested_at_step = flight->step.value_or(control_step.value_or(kStampAbsent));
                        } else if (watch.requested_at_step == kStampAbsent && control_step) {
                            watch.requested_at_step = *control_step;
                        }
                        if (flight->updates(rs.catalog_id, rs.wire_catalog_id)) {
                            rhythm.request_pending = true;
                            rhythm.request_step = watch.requested_at_step;
                        }
                    }
                } else {
                    rhythm.kind = SourceUpdateKind::periodic;
                    const auto pit = program_every_map.find(rs.wire_catalog_id);
                    rhythm.declared_every = (pit != program_every_map.end()) ? pit->second : 1;
                }
                freshness_.set_source_rhythm(source_key, rhythm);

                ObservedViewStamp& srec = view_stamps_[source_key];
                if (scoped) {
                    if (!history_matches_current_run) continue;
                    if (shown.live_cursor) {
                        if (!shown.evaluations) continue;
                        const auto& lanes = shown.evaluations->lanes;
                        const auto observation = lanes.find(rs.wire_catalog_id);
                        if (observation == lanes.end()) continue;
                        const auto tensor = observation->second.visible();
                        const auto payload = tensor.storage_owner();
                        if (payload.owner_before(srec.evaluation_payload) ||
                            srec.evaluation_payload.owner_before(payload)) {
                            srec.evaluation_payload = payload;
                            const auto role = caliper_builder::read_evaluation_tensor(tensor, rs.evaluation_role);
                            if (!role.tensor.valid() || !role.step || *role.step < 0) {
                                srec.evaluation_id.clear();
                                freshness_.erase(source_key);
                            } else if (role.id != srec.evaluation_id || *role.step != srec.step) {
                                srec.evaluation_id = role.id;
                                srec.step = *role.step;
                                // Catalog arrival metadata can belong to a newer, still unaccepted frame.
                                freshness_.observe_stamp(source_key, ViewStamp{srec.step, wall_now}, wall_now);
                            }
                        }
                    }
                    panel_source_keys.push_back(source_key);
                    continue;
                }

                // The step of the received data is the step of its copy. A kept step or the time of the catalog completes
                // a record that has none. The history can be newer than the copy, thus it never replaces that step.
                bool canonical_changed = false;
                // The graph has the kept steps of the instrument of the app window alone.
                if (app_window && history_matches_current_run && shown.live_cursor) {
                    std::optional<std::int64_t> hist_step;
                    const auto observe = [&](const std::string& id) {
                        const auto it = history.latest.find(id);
                        if (it != history.latest.end() && (!hist_step || it->second > *hist_step))
                            hist_step = it->second;
                    };
                    for (const auto& sid : rs.source_ids) observe(sid);
                    if (!hist_step) observe(rs.wire_catalog_id);
                    if (hist_step.has_value() && srec.step == kStampAbsent) {
                        srec.step = *hist_step;
                        srec.wall_ns = wall_now;
                        canonical_changed = true;
                    }
                }
                if (srec.wall_ns == kStampAbsent) {
                    const auto& entries = frame->catalog->entries;
                    const auto desc = entries.find(rs.wire_catalog_id);
                    if (desc != entries.end() && desc->second.updated_at) {
                        if (const auto parsed_ns = parse_utc_iso8601_ns(*desc->second.updated_at)) {
                            srec.wall_ns = *parsed_ns;
                            canonical_changed = true;
                        }
                    }
                    if (srec.step != kStampAbsent && srec.wall_ns == kStampAbsent) {
                        srec.wall_ns = wall_now;
                        canonical_changed = true;
                    }
                }
                if (canonical_changed && (srec.step != kStampAbsent || srec.wall_ns != kStampAbsent)) {
                    freshness_.observe_stamp(source_key, ViewStamp{srec.step, srec.wall_ns}, wall_now, 1);
                }
                panel_source_keys.push_back(source_key);
            }

            freshness_.bind_panel_sources(shown.prefix + panel.id, panel_source_keys);
        }
    }
    set_panel_header_freshness_fn(attached ? &AliveHost::query_singleton_panel_freshness : nullptr);

    // 5. Agent Presence from side chat + pending command approvals.
    const std::vector<caliper_builder::PendingApproval> empty;
    const auto& pending_approvals = frame ? frame->approvals->list->pending : empty;
    if (in.side_chat) {
        presence_ = summarize_agent_presence(in.side_chat->header(), in.side_chat->items(), pending_approvals);
    } else if (!pending_approvals.empty()) {
        presence_ = summarize_agent_presence(caliper_host::ChatHeader{}, {}, pending_approvals);
    } else {
        presence_ = {};
    }
}

std::optional<PanelHeaderFreshness> AliveHost::panel_header_freshness(std::string_view panel_id) const {
    if (!has_synced_ || panel_id.empty()) return std::nullopt;
    const ViewFreshness vf = freshness_.evaluate(panel_id, last_wall_now_ns_, run_ctx_);
    if (!vf.has_data || vf.step_text.empty()) return std::nullopt;
    PanelHeaderFreshness out;
    out.step_text = vf.step_text;
    out.age_text = vf.age_text;
    out.is_behind = vf.is_behind;
    return out;
}

std::vector<caliper_ui::StatusItem> AliveHost::status_items(bool with_agent) {
    if (!has_synced_) return {};
    using caliper_ui::StatusFact;
    std::vector<caliper_ui::StatusItem> items;
    items.push_back({StatusFact::run, {}, {}, "alive:status-heartbeat"});
    items.back().width = status_heartbeat_width(heartbeat_snap_);
    items.back().draw = [this] {
        bool clicked = false;
        const bool has_log = launch_log_.has_launch();
        const ImRect rect = draw_status_heartbeat(heartbeat_snap_, &clicked, has_log);
        if (clicked && has_log) launch_log_.toggle_details();
        return rect;
    };
    items.push_back(caliper_ui::status_plate_item(StatusFact::connection, connection_status(connection_pill_), "alive:connection-pill"));
    if (auto agent = agent_status(presence_); with_agent && !agent.text.empty())
        items.push_back(caliper_ui::status_plate_item(StatusFact::agent, std::move(agent), "alive:agent-presence"));
    return items;
}

void AliveHost::draw_launch_log_overlay(const ImRect& work_area, std::map<std::string, ImRect>* items) {
    if (build_mode_ || !has_synced_ || !launch_log_.has_launch()) return;
    if (!launch_log_.should_show_content_bar() && !launch_log_.should_show_details_dropdown()) return;

    ImRect details_btn;
    ImRect close_btn;
    caliper_alive::draw_launch_log_overlay(
        work_area, launch_log_, last_steady_now_ns_, 0.0f, &details_btn, &close_btn);
    if (items) {
        if (details_btn.GetWidth() > 0.0f && details_btn.GetHeight() > 0.0f) {
            (*items)["alive:launch-details"] = details_btn;
        }
        if (close_btn.GetWidth() > 0.0f && close_btn.GetHeight() > 0.0f) {
            (*items)["alive:launch-close"] = close_btn;
        }
    }
}

AliveHost& alive_host() {
    static AliveHost host;
    return host;
}

void set_host_build_mode(bool build_mode) {
    alive_host().set_build_mode(build_mode);
}

std::vector<caliper_ui::StatusItem> host_alive_status_items(bool with_agent) {
    return alive_host().status_items(with_agent);
}

void draw_host_launch_log_overlay(const ImRect& work_area, std::map<std::string, ImRect>* items) {
    alive_host().draw_launch_log_overlay(work_area, items);
}

caliper_builder::PageStatus host_link_status() {
    return alive_host().has_synced() ? connection_status(alive_host().connection()) : caliper_builder::PageStatus{};
}

caliper_builder::PageStatus host_agent_status() { return agent_status(alive_host().agent_presence()); }

TabActivity host_tab_activity(std::string_view tab_id) { return alive_host().tabs().activity(tab_id); }

}  // namespace caliper_alive
