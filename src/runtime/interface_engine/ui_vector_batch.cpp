// Implements the triangle batch. An index of a waiting vertex counts from the start of the batch, and `flush` adds the
// position of the batch in the draw list.
#include "runtime/interface_engine/ui_vector_batch.h"

#include "runtime/interface_engine/ui_plane_geometry.h"

#include <imgui_internal.h>

#include <cstring>

namespace caliper_ui {
namespace {

// One call of ImDrawList::PrimReserve takes at most these triangles. They have at most 49,152 vertices, which stay below
// the limit of a 16-bit index, thus a list with vertex offsets can address each full batch.
constexpr std::size_t kVectorBatchTrianglesMax = 16384;
constexpr std::size_t kBatchVerticesMax = kVectorBatchTrianglesMax * 3;
static_assert(kBatchVerticesMax < 65536, "kBatchVerticesMax must stay within 16-bit ImDrawIdx");

}  // namespace

void TriangleBatch::begin(ImDrawList* list) {
    drop_waiting();
    list_ = list;
    counts_ = Counts{};
}

void TriangleBatch::flush() {
    if (indices_.empty()) {
        vertices_.clear();
        return;
    }
    const std::size_t vtx_count = vertices_.size();
    const std::size_t idx_count = indices_.size();

    if (list_ != nullptr) {
        const bool allow_vtx_offset = (list_->Flags & ImDrawListFlags_AllowVtxOffset) != 0;
        if constexpr (sizeof(ImDrawIdx) == 2) {
            if (!allow_vtx_offset &&
                static_cast<std::size_t>(list_->_VtxCurrentIdx) + vtx_count > 65535u) {
                drop_waiting();
                return;
            }
        }
        list_->PrimReserve(static_cast<int>(idx_count), static_cast<int>(vtx_count));
        const unsigned int base_idx = list_->_VtxCurrentIdx;
        std::memcpy(list_->_VtxWritePtr, vertices_.data(), vtx_count * sizeof(ImDrawVert));
        list_->_VtxWritePtr += vtx_count;

        ImDrawIdx* dst_idx = list_->_IdxWritePtr;
        for (std::size_t i = 0; i < idx_count; ++i)
            dst_idx[i] = static_cast<ImDrawIdx>(base_idx + indices_[i]);
        list_->_IdxWritePtr += idx_count;
        list_->_VtxCurrentIdx += static_cast<unsigned int>(vtx_count);
    }

    counts_.vertices += vtx_count;
    counts_.triangles += idx_count / 3;
    drop_waiting();
}

void TriangleBatch::end() {
    drop_waiting();
    list_ = nullptr;
}

void TriangleBatch::rewind(const Counts& counts) {
    drop_waiting();
    counts_ = counts;
}

ImVec2 TriangleBatch::white_uv() const {
    if (list_ != nullptr && list_->_Data != nullptr)
        return list_->_Data->TexUvWhitePixel;
    return ImVec2(0.0f, 0.0f);
}

float TriangleBatch::fringe_scale() const {
    if (list_ != nullptr && list_->_FringeScale > 0.0f)
        return list_->_FringeScale;
    return 1.0f;
}

void TriangleBatch::push_tri(
    ImVec2 p0,
    ImU32 c0,
    ImVec2 p1,
    ImU32 c1,
    ImVec2 p2,
    ImU32 c2,
    ImVec2 uv) {
    if (!is_finite_pt(p0.x, p0.y) || !is_finite_pt(p1.x, p1.y) || !is_finite_pt(p2.x, p2.y))
        return;
    if ((indices_.size() / 3) + 1 > kVectorBatchTrianglesMax ||
        vertices_.size() + 3 > kBatchVerticesMax) {
        flush();
    }
    const std::uint16_t base = static_cast<std::uint16_t>(vertices_.size());
    vertices_.push_back(ImDrawVert{p0, uv, c0});
    vertices_.push_back(ImDrawVert{p1, uv, c1});
    vertices_.push_back(ImDrawVert{p2, uv, c2});
    indices_.push_back(base);
    indices_.push_back(static_cast<std::uint16_t>(base + 1));
    indices_.push_back(static_cast<std::uint16_t>(base + 2));
}

void TriangleBatch::push_quad(
    ImVec2 p0,
    ImU32 c0,
    ImVec2 p1,
    ImU32 c1,
    ImVec2 p2,
    ImU32 c2,
    ImVec2 p3,
    ImU32 c3,
    ImVec2 uv) {
    if (!is_finite_pt(p0.x, p0.y) || !is_finite_pt(p1.x, p1.y) ||
        !is_finite_pt(p2.x, p2.y) || !is_finite_pt(p3.x, p3.y)) {
        return;
    }
    if ((indices_.size() / 3) + 2 > kVectorBatchTrianglesMax ||
        vertices_.size() + 4 > kBatchVerticesMax) {
        flush();
    }
    const std::uint16_t base = static_cast<std::uint16_t>(vertices_.size());
    vertices_.push_back(ImDrawVert{p0, uv, c0});
    vertices_.push_back(ImDrawVert{p1, uv, c1});
    vertices_.push_back(ImDrawVert{p2, uv, c2});
    vertices_.push_back(ImDrawVert{p3, uv, c3});
    indices_.push_back(base);
    indices_.push_back(static_cast<std::uint16_t>(base + 1));
    indices_.push_back(static_cast<std::uint16_t>(base + 2));
    indices_.push_back(base);
    indices_.push_back(static_cast<std::uint16_t>(base + 2));
    indices_.push_back(static_cast<std::uint16_t>(base + 3));
}

void TriangleBatch::push_textured_quad(
    ImVec2 p0,
    ImVec2 uv0,
    ImVec2 p1,
    ImVec2 uv1,
    ImVec2 p2,
    ImVec2 uv2,
    ImVec2 p3,
    ImVec2 uv3,
    ImU32 col) {
    if (!is_finite_pt(p0.x, p0.y) || !is_finite_pt(p1.x, p1.y) ||
        !is_finite_pt(p2.x, p2.y) || !is_finite_pt(p3.x, p3.y)) {
        return;
    }
    if ((indices_.size() / 3) + 2 > kVectorBatchTrianglesMax ||
        vertices_.size() + 4 > kBatchVerticesMax) {
        flush();
    }
    const std::uint16_t base = static_cast<std::uint16_t>(vertices_.size());
    vertices_.push_back(ImDrawVert{p0, uv0, col});
    vertices_.push_back(ImDrawVert{p1, uv1, col});
    vertices_.push_back(ImDrawVert{p2, uv2, col});
    vertices_.push_back(ImDrawVert{p3, uv3, col});
    indices_.push_back(base);
    indices_.push_back(static_cast<std::uint16_t>(base + 1));
    indices_.push_back(static_cast<std::uint16_t>(base + 2));
    indices_.push_back(base);
    indices_.push_back(static_cast<std::uint16_t>(base + 2));
    indices_.push_back(static_cast<std::uint16_t>(base + 3));
}

void TriangleBatch::drop_waiting() {
    vertices_.clear();
    indices_.clear();
}

}  // namespace caliper_ui
