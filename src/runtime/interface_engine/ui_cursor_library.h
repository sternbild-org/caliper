// The cursor library reads the frame cursor and combines the writes of one piece.
// The VM thread owns it. Invalid input raises a Luau error. The host applies the result.
#pragma once

#include "runtime/interface_engine/ui_frame.h"

#include "lua.h"

#include <cstddef>
#include <optional>
#include <vector>

namespace caliper_ui {

class UiBackend;

// Each VM keeps one cursor across the slices of a draw. A new draw starts with the host cursor.
class UiCursorLibrary {
public:
    static void register_library(lua_State* state);
    void reset();
    void begin_frame(const UiCursorInfo& input, std::size_t step_limit);
    void append_write(std::vector<UiCursorWrite>& writes) const;

private:
    static int l_cursor_get(lua_State* state);
    static int l_cursor_set(lua_State* state);
    static int l_cursor_step(lua_State* state);
    static int l_cursor_follow(lua_State* state);
    void record_write(UiBackend& backend, UiCursorWrite write);

    UiCursorInfo working_cursor_;
    std::optional<UiCursorWrite> folded_write_;
    UiCursorWrite area_cursor_;
};

}  // namespace caliper_ui
