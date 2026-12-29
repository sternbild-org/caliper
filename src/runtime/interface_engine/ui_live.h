// Defines how live UI panels run pieces and publish frames.
// The display thread owns all panel members except the generation.
#pragma once

#include "runtime/interface_engine/ui_clock.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_panel_host.h"
#include "runtime/interface_engine/ui_input.h"
#include "runtime/interface_engine/ui_replay.h"
#include "runtime/interface_engine/ui_snapshot_filter.h"

#include <optional>

namespace caliper_ui {

class LiveWorker;
class UiPanelPublication;
// All members except the generation belong to the display thread.
class UiLivePanel {
public:
    virtual ~UiLivePanel() = default;
    virtual void set_provider(UiSceneProvider* provider) = 0;
    virtual void load(const std::string& id, const std::string& source, const UiFrameLimits& limits, bool restart = false) = 0;
    virtual void stop() = 0;
    virtual void clear() = 0;
    virtual bool pressed() = 0;
    virtual bool control_visible() const = 0;
    virtual bool busy() const = 0;
    virtual std::optional<bool> compiled() const = 0;
    // A placement lives only across the current display pass. The worker
    // receives a snapshot, never a reference to this decision or its callbacks.
    struct Placement {
        std::uint64_t current = 0;
        std::function<void(UiFrameInput&, const UiFrameInput*)> controls;
        // True when it took an input of this draw. The picture of the draw can be discarded after that.
        std::function<bool(const UiFrameInput&, UiPanelDrawOutput&)> intake;
        bool draw_previous = false;
        bool mark_previous = false;
        bool publishing() const { return publish; }
        bool pending() const;
        bool active() const;
        bool ready(std::uint64_t revision) const;
        // Return the retained input only when the old body occupies this anchor.
        const UiFrameInput* stage(std::uint64_t revision);
        void commit(UiPanelDrawOutput& out, const UiFrameInput& now);
        void discard();

    private:
        friend class UiLivePanel;
        friend class LiveWorker;
        LiveWorker* panel = nullptr;
        UiPanelPublication* publication = nullptr;
        UiPieceReplay::Anchor anchor;
        enum class Fallback { none, current, previous };
        Fallback fallback = Fallback::none;
        bool uploaded = false;
        bool held_mark_in_chrome = false;
        bool publish = false;
        bool placed = false;
    };

    static void cancel_actions(UiPanelHost& host);
    // Borrow the displayed input only for a frame that installed this replay.
    static const UiFrameInput* linked_frame(const UiPanelHost& host, int frame);
    static UiPanelDrawOutput draw_linked(UiPanelHost& host, ImVec2 min, ImVec2 max, const UiFrameInput& input,
                                         const UiLookColors& look, Placement& placement,
                                         UiLiveFrameBudget* display_budget = nullptr);
    virtual bool ready_to_publish() const = 0;
    virtual bool kick(ImVec2 min, ImVec2 max, const UiFrameInput& input, const UiLookColors& look) = 0;
    virtual UiPanelDrawOutput draw(ImVec2 min, ImVec2 max, const UiFrameInput& input, const UiLookColors& look,
                           UiLiveFrameBudget* display_budget = nullptr, Placement* placement = nullptr) = 0;

    UiDiagnostic diagnostic;
    std::size_t current_memory_bytes = 0;
    std::size_t peak_memory_bytes = 0;
    bool stopped = false;
    virtual void cancel_action() = 0;
    virtual const UiFrameInput* displayed_frame(int frame) const = 0;
};

// A null worker selects cooperative execution on the display thread.
std::unique_ptr<UiLivePanel> make_live_worker(UiPieceInput& input);
} // namespace caliper_ui
