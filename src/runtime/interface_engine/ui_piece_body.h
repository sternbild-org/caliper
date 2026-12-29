// Record the spans of a piece on its draw thread and test their visibility.
// The caller owns the window and draw lists. An empty capture has no visible body.
#pragma once

#include <imgui.h>
#include <imgui_internal.h>

#include <cstddef>
#include <map>
#include <vector>

namespace caliper_ui {

// Record the vertices submitted between child decorations. Draw channels can
// reorder indices and merge commands, but they do not move these vertices.
class UiPieceBody {
public:
    void start(ImGuiWindow& root);
    void pause();
    void resume();
    bool visible(const ImDrawData& data) const;
    std::size_t bytes() const { return bytes_; }

private:
    struct Span { unsigned first, end; };
    ImGuiWindow* root_ = nullptr;   // borrowed until the frame checks visibility
    unsigned first_ = 0;
    std::map<const ImDrawList*, std::vector<Span>> spans_;
    std::size_t bytes_ = 0;
};

}  // namespace caliper_ui
