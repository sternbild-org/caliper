// Run one panel on the frame thread and choose the piece, review or error view.
// The caller keeps the scene provider alive. Publication retains complete frames across draws.
#pragma once

#include "runtime/interface_engine/ui_foreign_review_card.h"
#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_imgui_look.h"
#include "runtime/interface_engine/ui_limits.h"

#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace caliper_ui {

class UiPieceInput;

class UiPanelHost {
public:
    enum class Mode { Synchronous, Live };
    explicit UiPanelHost(Mode mode = Mode::Synchronous);
    void stop();
    void restart();
    bool busy() const;
    bool frame_suspended() const;
    bool stopped() const;
    // No result for an absent, stopped or refused piece.
    std::optional<bool> compiled() const;
    bool control_press();
    ~UiPanelHost();
    UiPanelHost(const UiPanelHost&) = delete;
    UiPanelHost& operator=(const UiPanelHost&) = delete;

    void set_scene_provider(UiSceneProvider* provider);

    void set_piece(
        std::string program_id,
        std::string piece_hash,
        std::string source,
        const UiFrameLimits& lim = {});

    void set_refused(std::string program_id, UiDiagnostic refusal);

    void set_foreign_review(UiForeignReviewInfo info);

    bool has_ready_live_frame() const;
    bool kick_live(
        ImVec2 content_min,
        ImVec2 content_max,
        const UiFrameInput& input,
        const UiLookColors& look);

    UiPanelDrawOutput draw(
        ImVec2 content_min,
        ImVec2 content_max,
        const UiFrameInput& input,
        const UiLookColors& look,
        bool stock_plot_selection = false,
        UiLiveFrameBudget* display_budget = nullptr);

    // Forgets every kept and candidate frame: the input of the panel was replaced, for example by
    // another run. The next frame starts from the loading surface.
    void reset_frames();

    const UiDiagnostic& diagnostic() const;
    std::uint64_t frames_drawn() const;
    double quality_frame_ms() const;
    std::size_t collect_garbage();
    std::size_t current_memory_bytes() const;
    std::size_t peak_memory_bytes() const;
    const UiPieceInput& piece_input() const;

private:
    bool control_press(const std::string& panel_id);
    void select_piece_context() const;
    friend class UiPieceContextScope;
    friend class UiLivePanel;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace caliper_ui
