// The write position of an ImDrawList: the sizes of its buffers, the write pointers as offsets, its last command and the
// depths of its clip and texture stacks. A caller takes the position before it draws, and it goes back to the position
// to drop all that was drawn after it.
//
// The clip of a canvas and the counts of its output do not belong here. The vector surface owns them.
//
// A cursor is a value, and the caller owns the list. Both functions run on the thread that draws into the list. A list
// that the caller changed below the position is not an error: `restore` keeps what the list still has.
#pragma once

#include <imgui.h>

namespace caliper_ui {

class DrawListCursor {
public:
    static DrawListCursor capture(const ImDrawList& list);
    // The list must be the one of `capture`. A stack that lost entries of the time before `capture` does not get them
    // back. The list then takes the clip or texture that is on top now.
    void restore(ImDrawList& list) const;

private:
    int vtx_size_ = 0;
    int idx_size_ = 0;
    int cmd_size_ = 0;
    ImDrawCmd tail_cmd_{};
    unsigned int vtx_current_idx_ = 0;
    // The offset of a write pointer is -1 when the list has no buffer.
    int vtx_write_offset_ = -1;
    int idx_write_offset_ = -1;
    ImDrawCmdHeader cmd_header_{};
    int clip_stack_size_ = 0;
    int texture_stack_size_ = 0;
};

}  // namespace caliper_ui
