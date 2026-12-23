#pragma once
// A panel as a page shows it in one frame (design: Frame Snapshot). The session sequence is the only
// writer of the phase of a panel, and each reader gets the panel in one of three forms:
//   - loading: no complete data in the scope. A reader draws the loading bar from the wait.
//   - settled: complete data, or an explicit state (a resolve error, a source that no run supplies).
//   - held:    the last shown data, and the wait for the newer data that replaces it.
// No form holds a part of a frame. Thus "a loading bar until all sources are ready, then all at once"
// and "an update in place, never a clear" are properties of this type and not of a draw function.
//
// advance_panel() is the one function that selects the form. It is a pure function of the track of
// the panel and the new resolve, and it runs where the snapshot is made.
#include <core/blueprint/blueprint.h>
#include <core/session/resolve.h>
#include <core/source_gate.h>

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace caliper_builder {

// The identity of a decoded payload within one document, run and catalog revision.
std::uint64_t display_generation(const PanelData& panel);

// The publication tracks every kind of panel in the instrument.
inline constexpr bool shown_by_snapshot(blueprint::Primitive kind) {
    return kind == blueprint::Primitive::heatmap || kind == blueprint::Primitive::image ||
           kind == blueprint::Primitive::table || kind == blueprint::Primitive::histogram ||
           kind == blueprint::Primitive::series || kind == blueprint::Primitive::points ||
           kind == blueprint::Primitive::text || kind == blueprint::Primitive::scene ||
           kind == blueprint::Primitive::ui;
}

// What a panel waits for, as the session knows it. The stages of the GPU of one client (upload, first
// frame) belong to the draw of that client.
struct PanelWait {
    // The bound sources of the newest resolve, with the state of each (caliper::source_gate()).
    std::vector<caliper::BoundSource> sources;
    // The loader is at work (resolve.busy), and the newest resolve has no source states.
    bool loader_busy = false;
};
bool operator==(const PanelWait& a, const PanelWait& b);

// The values that the option references of a panel read in the frame (`range`, `x_range`, `y_range`,
// `colormap`). An absent value keeps the option of the blueprint.
struct PanelOptionValues {
    std::optional<std::string> colormap;
    std::optional<std::array<double, 2>> range;
    std::optional<std::array<double, 2>> x_range;
    std::optional<std::array<double, 2>> y_range;
};
bool operator==(const PanelOptionValues& a, const PanelOptionValues& b);

// The option values of `panel` now. A null `chain` or one without a value store gives none.
PanelOptionValues panel_option_values(const blueprint::Panel& panel, const ChainContext* chain);
// `panel` with `values` in the place of its option references.
blueprint::Panel panel_with_options(const blueprint::Panel& panel, const PanelOptionValues& values);

class ShownPanel {
public:
    enum class Phase { loading, settled, held };

    ShownPanel() = default;   // loading, for no panel
    static ShownPanel loading(std::string panel, PanelWait wait);
    // Null `data` gives loading, because a settled or held panel always has data.
    static ShownPanel settled(std::shared_ptr<const PanelData> data, PanelOptionValues options, Error notice = {});
    static ShownPanel held(std::shared_ptr<const PanelData> data, PanelOptionValues options, Error notice,
                           PanelWait wait);

    Phase phase() const { return phase_; }
    const std::string& panel() const { return panel_; }
    // Null only in loading.
    const std::shared_ptr<const PanelData>& data() const { return data_; }
    // Null only in settled.
    const PanelWait* wait() const { return phase_ == Phase::settled ? nullptr : &wait_; }
    // The option values that data() draws with.
    const PanelOptionValues& options() const { return options_; }
    // The error that the header shows while data() stays: a reference with a value out of range.
    const Error& notice() const { return notice_; }

private:
    Phase phase_ = Phase::loading;
    std::string panel_;
    std::shared_ptr<const PanelData> data_;
    PanelOptionValues options_;
    Error notice_;
    PanelWait wait_;
};

const char* to_string(ShownPanel::Phase phase);
bool shown_phase_from_string(std::string_view text, ShownPanel::Phase& out);

// What the publication keeps for one panel between frames, in one scope (a run and a document).
struct PanelTrack {
    // The panel as each reader gets it. The pointer changes only when the form or a member changes,
    // thus a reader compares pointers to learn that a panel stayed.
    std::shared_ptr<const ShownPanel> shown;
    // The resolve that advance_panel() saw last.
    std::shared_ptr<const PanelData> resolved;
    // The last data with complete sources and no error.
    std::shared_ptr<const PanelData> last_good;
};

// Moves `track` to the form that `resolved` gives, and returns true when track.shown changed. `options`
// are the option values of the frame of `resolved`. A call with the resolve that the track saw last
// changes nothing. The rules are those of the design page (Panel Rules):
//   - resolve.busy keeps a shown frame as held, and stays loading without one;
//   - sources that are not complete, none of them unavailable, keep the shown frame as held when the
//     panel had complete data, and give loading without it;
//   - an unavailable source is an answer: settled, with the resolve as its explicit state;
//   - resolve.out_of_range for the panel or for an entity keeps the last complete data of the panel or
//     of that entity, settled, with the error as the notice;
//   - each other resolve is settled, and one without an error becomes the last complete data.
bool advance_panel(PanelTrack& track, std::shared_ptr<const PanelData> resolved, PanelOptionValues options);

// The JSON form of one shown panel in a page frame:
//   {"panel", "phase": "loading" | "settled" | "held", "data"?: index, "own"?: panel,
//    "options"?: {"colormap"?, "range"?, "x_range"?, "y_range"?}, "notice"?: {"code", "message", "where"},
//    "wait"?: {"sources": [{"source", "slot", "state", "step"?, "on_demand", "no_history",
//                           "evaluation_id", "parent_evaluation"}], "loader_busy"}}
// "data" is the index in the frame's panels when data() is that object, and "own" is the data itself
// (panel_snapshot.h) when the shown data is older than the resolve of the frame.
nlohmann::json shown_panel_json(const ShownPanel& shown, const std::vector<std::shared_ptr<const PanelData>>& panels);
bool shown_panel_from_json(const nlohmann::json& value, const std::vector<std::shared_ptr<const PanelData>>& panels,
                           ShownPanel* out, std::string* why);

}  // namespace caliper_builder
