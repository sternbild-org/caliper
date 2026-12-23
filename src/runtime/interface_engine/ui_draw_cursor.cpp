// Implements the draw list cursor. A write pointer is kept as an offset, because a buffer moves in memory when it grows.
#include "runtime/interface_engine/ui_draw_cursor.h"

#include <imgui_internal.h>

#include <cstddef>

namespace caliper_ui {

DrawListCursor DrawListCursor::capture(const ImDrawList& list) {
    DrawListCursor at;
    at.vtx_size_ = list.VtxBuffer.Size;
    at.idx_size_ = list.IdxBuffer.Size;
    at.cmd_size_ = list.CmdBuffer.Size;
    if (list.CmdBuffer.Size > 0)
        at.tail_cmd_ = list.CmdBuffer[list.CmdBuffer.Size - 1];
    at.vtx_current_idx_ = list._VtxCurrentIdx;
    if (list._VtxWritePtr != nullptr && list.VtxBuffer.Data != nullptr) {
        const std::ptrdiff_t off = list._VtxWritePtr - list.VtxBuffer.Data;
        at.vtx_write_offset_ = (off >= 0 && off <= list.VtxBuffer.Size)
            ? static_cast<int>(off)
            : list.VtxBuffer.Size;
    } else {
        at.vtx_write_offset_ = -1;
    }
    if (list._IdxWritePtr != nullptr && list.IdxBuffer.Data != nullptr) {
        const std::ptrdiff_t off = list._IdxWritePtr - list.IdxBuffer.Data;
        at.idx_write_offset_ = (off >= 0 && off <= list.IdxBuffer.Size)
            ? static_cast<int>(off)
            : list.IdxBuffer.Size;
    } else {
        at.idx_write_offset_ = -1;
    }
    at.cmd_header_ = list._CmdHeader;
    at.clip_stack_size_ = list._ClipRectStack.Size;
    at.texture_stack_size_ = list._TextureStack.Size;
    return at;
}

void DrawListCursor::restore(ImDrawList& list) const {
    while (list._TextureStack.Size > texture_stack_size_)
        list.PopTexture();
    while (list._ClipRectStack.Size > clip_stack_size_)
        list.PopClipRect();

    if (vtx_size_ >= 0 && vtx_size_ <= list.VtxBuffer.Size)
        list.VtxBuffer.resize(vtx_size_);
    if (idx_size_ >= 0 && idx_size_ <= list.IdxBuffer.Size)
        list.IdxBuffer.resize(idx_size_);

    list._VtxCurrentIdx = vtx_current_idx_;
    if (list.VtxBuffer.Data != nullptr && vtx_write_offset_ >= 0 &&
        vtx_write_offset_ <= list.VtxBuffer.Size) {
        list._VtxWritePtr = list.VtxBuffer.Data + vtx_write_offset_;
    } else {
        list._VtxWritePtr = (list.VtxBuffer.Size > 0 && list.VtxBuffer.Data != nullptr)
            ? (list.VtxBuffer.Data + list.VtxBuffer.Size)
            : nullptr;
    }
    if (list.IdxBuffer.Data != nullptr && idx_write_offset_ >= 0 &&
        idx_write_offset_ <= list.IdxBuffer.Size) {
        list._IdxWritePtr = list.IdxBuffer.Data + idx_write_offset_;
    } else {
        list._IdxWritePtr = (list.IdxBuffer.Size > 0 && list.IdxBuffer.Data != nullptr)
            ? (list.IdxBuffer.Data + list.IdxBuffer.Size)
            : nullptr;
    }

    ImDrawCmdHeader restored_header = cmd_header_;
    if (list._ClipRectStack.Size < clip_stack_size_) {
        restored_header.ClipRect = (list._ClipRectStack.Size > 0)
            ? list._ClipRectStack.Data[list._ClipRectStack.Size - 1]
            : (list._Data != nullptr ? list._Data->ClipRectFullscreen : cmd_header_.ClipRect);
    }
    if (list._TextureStack.Size < texture_stack_size_) {
        restored_header.TexRef = (list._TextureStack.Size > 0)
            ? list._TextureStack.Data[list._TextureStack.Size - 1]
            : ImTextureRef();
    }
    list._CmdHeader = restored_header;

    if (cmd_size_ > 0) {
        if (list.CmdBuffer.Size >= cmd_size_) {
            list.CmdBuffer.resize(cmd_size_);
        } else if (list.CmdBuffer.Size == cmd_size_ - 1) {
            list.CmdBuffer.push_back(tail_cmd_);
        }
        if (list.CmdBuffer.Size == cmd_size_) {
            ImDrawCmd& tail = list.CmdBuffer[cmd_size_ - 1];
            tail = tail_cmd_;
            if (list._ClipRectStack.Size < clip_stack_size_)
                tail.ClipRect = list._CmdHeader.ClipRect;
            if (list._TextureStack.Size < texture_stack_size_)
                tail.TexRef = list._CmdHeader.TexRef;
        }
    } else {
        list.CmdBuffer.resize(0);
    }
}

}  // namespace caliper_ui
