// Manage nested tables on the piece thread. The backend supplies the header font.
// A failed begin leaves the parent table and its scroll region open.
#pragma once

#include "protocol/base/thread_role.h"
#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_imgui_flow.h"
#include "runtime/interface_engine/ui_text_regions.h"

#include <imgui.h>

#include <string_view>
#include <vector>

namespace caliper_ui {

class UiPieceBody;

class ImGuiTables {
public:
    bool begin(std::string_view id, int cols, const UiTableOptions& opts, const UiLookColors& look,
               ImGuiFlow& flow, UiPieceBody& body, UiTextRegions& regions);
    void setup_column(std::string_view label, float width);
    void headers_row(ImFont* font);
    void swatches(const std::vector<UiTableHeaderSwatch>& swatches, const UiLookColors& look, ImFont* table_font);
    void source_rows(const UiTableSourceRows& rows, const UiLookColors& look);
    void next_row();
    bool next_column();
    void end(ImGuiFlow& flow, UiPieceBody& body, UiTextRegions& regions);
    bool open() const;

private:
    struct TableScope {
        bool pushed_style = false;
        bool booktabs = false;
        bool scroll_y = false;
        float row_height = 0.0f;
        int ncols = 0;
    };

    caliper_host::ThreadRole thread_;
    std::vector<TableScope> stack_ CALIPER_GUARDED_BY(thread_);
};

}  // namespace caliper_ui
