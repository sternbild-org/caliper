#pragma once

#include <imgui.h>
#include <imgui_internal.h>

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "runtime/ui/run_heartbeat.h"
#include "runtime/ui/window_bars.h"
#include <core/session/page_snapshot.h>

#if defined(CALIPER_WITH_ALIVE) && CALIPER_WITH_ALIVE

#include "app/alive/agent_presence.h"
#include "app/alive/connection_pill.h"
#include "app/alive/freshness.h"
#include "app/alive/load_log.h"
#include "app/alive/reason_line.h"
#include "app/alive/tab_activity.h"
#include "runtime/blueprint_runtime/view_header_format.h"
#include "core/platform/device_query.h"
#include "runtime/live/live_controls.h"
#include "runtime/live/live_net_source.h"

#include <core/session/program_host.h>

struct CaliperCore;

namespace caliper_builder {
class Session;
}  // namespace caliper_builder

namespace caliper_host {
class LiveCatalog;
}  // namespace caliper_host

namespace caliper_live {
class Attachment;
}  // namespace caliper_live

namespace caliper_alive {

// Steady monotonic clock in nanoseconds matching Python's time.monotonic_ns()
// and caliper_load::now() (CLOCK_UPTIME_RAW on Apple, steady_clock elsewhere).
std::int64_t now_steady_ns();

// Unix wall clock in nanoseconds matching UTC ISO-8601 timestamps in LiveCatalog.
std::int64_t now_wall_ns();

struct AliveTabSpec {
    std::string tab_id;
    std::string blueprint_path;
};

struct ObservedLiveView {
    std::string name;
    std::uint64_t updates = 0;
    std::int64_t step = kStampAbsent;
    std::uint64_t client_dropped = 0;
    std::optional<caliper_live::SnapshotLoss> snapshot_loss;
};

// What AliveHost::show() reads.
struct ShownFrameInput {
    caliper_builder::Session* session = nullptr;
    // Live stream attachment (when non-null, stream state and views are read from it).
    const caliper_live::Attachment* live = nullptr;
    std::string live_url;
    std::string live_session;                // when live == nullptr (headless unit tests)
    // The step of the attached run, from the readout that the run bar shows (caliper_host::LoadingRun::step()).
    std::optional<std::int64_t> live_step;
    std::string attached_managed_run_id;
    std::vector<caliper_builder::ProgramStatus> program_statuses;
    // Optional fallback dispatched evaluations keyed by RunControls eval lane key
    // ("owned:<52-hex>", "<key>", or "") when live == nullptr (headless unit tests).
    std::map<std::string, caliper_live::RunControls::EvalDispatch> in_flight_eval_requests;
    // The session can receive approvals before the first chat opens.
    const caliper_host::ChatReadout* side_chat = nullptr;
};

struct AliveHostFrameInput : ShownFrameInput {
    std::int64_t steady_now_ns = 0;
    std::int64_t wall_now_ns = 0;
    std::string renderer_name;
    const caliper_host::DeviceInfo* device = nullptr;
    std::string workspace_dir;
    bool build_mode = false;

    // Launch and managed run state.
    // An empty result means the request settled without starting a child.
    std::optional<std::string> app_launch_without_child;
    bool app_launch_owns_managed_run = false;
    std::string managed_run_id;
    std::string managed_run_state;
    std::string managed_run_error;
    std::string load_log_path;

    std::optional<caliper_live::NetSource::AttachmentState> net_attachment;
    std::string net_problem;
    void read_network_attachment(CaliperCore* core);
    std::optional<double> live_rate;
    // The copies that the frame publishes. The marks and the ages follow them, and not the stream, which can be newer.
    const caliper_host::LiveCatalog* copies = nullptr;

    // Optional fallback live stream inputs used when live == nullptr (headless unit tests).
    bool attached = false;
    bool producer_alive = false;
    bool live_pending = false;
    std::string live_run_state;
    std::vector<ObservedLiveView> live_views;

    std::vector<AliveTabSpec> tabs;   // of the project
    bool browser_page = false;        // a page of the browser session can show what the app window shows
};

class AliveHost {
public:
    AliveHost() = default;
    ~AliveHost();
    AliveHost(const AliveHost&) = delete;
    AliveHost& operator=(const AliveHost&) = delete;

    // Each function runs one time in each frame. sync() reads the run, the connection and the data that arrived, before
    // the frame is published, because the marks of the tabs and the late panels are a part of the publication.
    void sync(const AliveHostFrameInput& input);
    // show() reads what the published frame shows: the step of the run, the panels of each window and the approvals.
    void show(const ShownFrameInput& input);
    void reset();

    bool has_synced() const { return has_synced_; }
    void set_build_mode(bool build_mode) { build_mode_ = build_mode; }
    bool build_mode() const { return build_mode_; }
    std::int64_t steady_now_ns() const { return last_steady_now_ns_; }
    std::int64_t wall_now_ns() const { return last_wall_now_ns_; }

    const HeartbeatSnapshot& heartbeat() const { return heartbeat_snap_; }
    const ConnectionPillModel& connection() const { return connection_pill_; }
    const AgentPresenceSnapshot& agent_presence() const { return presence_; }
    LaunchLog& launch_log() { return launch_log_; }
    const LaunchLog& launch_log() const { return launch_log_; }
    const FreshnessTracker& freshness() const { return freshness_; }
    const TabActivityTracker& tabs() const { return tabs_; }

    std::optional<PanelHeaderFreshness> panel_header_freshness(std::string_view panel_id) const;

    // The panels whose source is behind the run, by instrument and panel, for the pages of the browser session. Empty
    // while no browser window shows an instrument. The frame loop gives them to the session (Session::set_late_panels).
    const std::map<std::string, caliper_builder::LatePanels>& late_panels() const { return late_panels_; }

    // The run and the connection, then the agent when `with_agent` is true, for the status bar of this frame.
    std::vector<caliper_ui::StatusItem> status_items(bool with_agent);
    void draw_launch_log_overlay(const ImRect& work_area, std::map<std::string, ImRect>* items = nullptr);

private:
    struct ObservedViewStamp {
        std::int64_t step = kStampAbsent;
        std::uint64_t updates = 0;
        std::int64_t wall_ns = kStampAbsent;
        std::weak_ptr<const void> evaluation_payload;
        std::string evaluation_id;
    };

    struct EvalRequestWatch {
        std::uint32_t request_id = 0;
        std::int64_t requested_at_step = kStampAbsent;
    };

    struct LateSource {
        std::int64_t arrived_ns = kStampAbsent;             // ViewFreshness::arrived_ns
        std::chrono::steady_clock::time_point arrived{};    // the same time in the clock of the encoder of Caliper API
    };

    struct BoundPanel {
        std::string key, instrument, panel;   // `key` as FreshnessTracker has it
    };

    struct CachedTabSources {
        std::uint64_t mtime_ticks = 0;
        bool has_mtime = false;
        std::vector<std::string> live_sources;
    };

    static std::optional<PanelHeaderFreshness> query_singleton_panel_freshness(std::string_view panel_id);

    std::vector<std::string> cached_live_sources_for_blueprint(const AliveTabSpec& tab, const std::string& workspace);

    bool has_synced_ = false;
    bool build_mode_ = false;
    std::optional<std::int64_t> launch_control_baseline_;
    bool prev_attached_ = false;
    bool saw_producer_alive_in_session_ = false;
    bool disconnected_in_session_ = false;
    std::int64_t last_steady_now_ns_ = 0;
    std::int64_t last_wall_now_ns_ = 0;
    std::string last_workspace_dir_;
    std::string last_managed_run_id_;
    std::string last_live_session_;

    HeartbeatTracker heartbeat_;
    HeartbeatInput heartbeat_in_;       // from sync(), complete in show()
    HeartbeatSnapshot heartbeat_snap_;
    ConnectionPillModel connection_pill_;
    FreshnessTracker freshness_;
    FreshnessRunContext run_ctx_;
    TabActivityTracker tabs_;
    AgentPresenceSnapshot presence_;
    LaunchLog launch_log_;

    std::map<std::string, ObservedViewStamp, std::less<>> view_stamps_;
    std::map<std::string, std::uint64_t, std::less<>> series_history_updates_;
    std::map<std::string, EvalRequestWatch> eval_watches_;
    std::vector<BoundPanel> bound_panels_;             // of the pages that a window shows
    std::map<std::string, LateSource> late_sources_;   // by the key of the bound panel
    std::map<std::string, caliper_builder::LatePanels> late_panels_;
    std::map<std::tuple<std::string, std::string, std::string>, CachedTabSources> tab_source_cache_;
    std::map<std::string, std::vector<std::string>> bound_tab_sources_;
};

AliveHost& alive_host();

void set_host_build_mode(bool build_mode);
std::vector<caliper_ui::StatusItem> host_alive_status_items(bool with_agent);
// The link with the script and the agent as the status bar of this window words them, for the pages of the browser.
caliper_builder::PageStatus host_link_status();
caliper_builder::PageStatus host_agent_status();
void draw_host_launch_log_overlay(const ImRect& work_area, std::map<std::string, ImRect>* items = nullptr);
TabActivity host_tab_activity(std::string_view tab_id);
inline const std::map<std::string, caliper_builder::LatePanels>& host_late_panels() { return alive_host().late_panels(); }

}  // namespace caliper_alive

#else  // !(defined(CALIPER_WITH_ALIVE) && CALIPER_WITH_ALIVE)

namespace caliper_alive {

struct TabActivity {
    std::uint64_t data_version = 0;
    std::string loss;
};

inline void set_host_build_mode(bool) {}
inline std::vector<caliper_ui::StatusItem> host_alive_status_items(bool) { return {}; }
inline caliper_builder::PageStatus host_link_status() { return {}; }
inline caliper_builder::PageStatus host_agent_status() { return {}; }
inline void draw_host_launch_log_overlay(const ImRect&, std::map<std::string, ImRect>* = nullptr) {}
inline TabActivity host_tab_activity(std::string_view) { return {}; }
inline std::map<std::string, caliper_builder::LatePanels> host_late_panels() { return {}; }

}  // namespace caliper_alive

#endif
