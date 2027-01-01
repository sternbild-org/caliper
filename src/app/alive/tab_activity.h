// `TabActivityTracker` counts data arrivals and summarizes lost snapshots for each instrument tab in the current run.
// It owns the tab bindings, source revisions and loss records. `AliveHost` updates the app's
// tracker on the frame thread. `ProjectTabs` decides which tabs have unread data.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_live {
struct SnapshotLoss;
}  // namespace caliper_live

namespace caliper_alive {

struct SourceLossReport {
    std::string source_key;
    std::uint64_t loss_seq = 0;
    std::uint64_t dropped_count = 0;
    std::optional<std::int64_t> at_step;
    std::string detail;
    std::optional<std::uint32_t> subscription;
};

// What the live sources of one instrument brought in the present run. ProjectTabs keeps the version of the data that the
// app window showed.
struct TabActivity {
    std::uint64_t data_version = 0;   // the arrivals after the first look at each source
    std::uint64_t lost_events = 0;
    std::string loss;                 // the lost snapshots as text, empty for none
};

SourceLossReport loss_report_from_snapshot_loss(std::string_view source_key,
                                                const caliper_live::SnapshotLoss& loss,
                                                std::uint64_t dropped_count = 0,
                                                std::optional<std::int64_t> at_step = std::nullopt,
                                                std::string_view detail = {});

class TabActivityTracker {
public:
    void bind_tab_sources(std::string_view tab_id, std::vector<std::string> source_keys);

    void observe_source_revision(std::string_view source_key, std::uint64_t revision);

    void observe_source_loss(const SourceLossReport& report);

    void reset_run_epoch();
    TabActivity activity(std::string_view tab_id) const;
    void clear();

private:
    struct LossState {
        std::uint64_t last_loss_seq = 0;
        std::optional<std::uint32_t> last_subscription;
        std::uint64_t last_dropped_count = 0;
        std::optional<std::int64_t> last_step;
        std::uint64_t events = 0;
        std::string detail;
    };

    struct TabState {
        std::map<std::string, std::uint64_t, std::less<>> arrivals;   // of each bound source
        std::map<std::string, LossState, std::less<>> losses;
        std::uint64_t lost_events = 0;
        std::string loss;
    };

    static bool apply_loss_state(LossState& state, const SourceLossReport& report, std::uint64_t* added_events);
    static void rebuild_loss_summary(TabState& tab);

    std::map<std::string, TabState, std::less<>> tabs_;
    std::map<std::string, std::uint64_t, std::less<>> source_revisions_;
    std::map<std::string, LossState, std::less<>> source_losses_;
};

}  // namespace caliper_alive
