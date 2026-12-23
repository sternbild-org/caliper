#include "runtime/interface_engine/ui_vector_batch.h"

#include <doctest/doctest.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cstddef>
#include <limits>

namespace {

using caliper_ui::TriangleBatch;

constexpr ImU32 kColor = IM_COL32(200, 220, 255, 255);
// The vertices of 16,384 triangles.
constexpr int kFullBatchVertices = 49152;

// A draw list works without a context, a window or a font.
struct ListFixture {
    ImDrawListSharedData shared;
    ImDrawList list{&shared};

    explicit ListFixture(ImDrawListFlags flags = ImDrawListFlags_AllowVtxOffset) {
        shared.InitialFlags = flags;
        shared.TexUvWhitePixel = ImVec2(0.25f, 0.75f);
        list._ResetForNewFrame();
    }
};

void push_unit_tri(TriangleBatch& batch, float at) {
    batch.push_tri(ImVec2(at, 0), kColor, ImVec2(at + 1, 0), kColor, ImVec2(at, 1), kColor, batch.white_uv());
}

void push_unit_quad(TriangleBatch& batch, float at) {
    batch.push_quad(ImVec2(at, 0), kColor, ImVec2(at + 1, 0), kColor, ImVec2(at + 1, 1), kColor, ImVec2(at, 1), kColor,
                    batch.white_uv());
}

}  // namespace

TEST_CASE("ui_vector_batch: flush writes the shapes in order behind the vertices of the list") {
    ListFixture f;
    f.list.PrimReserve(6, 4);
    f.list.PrimRect(ImVec2(0, 0), ImVec2(1, 1), kColor);

    TriangleBatch batch;
    batch.begin(&f.list);
    push_unit_tri(batch, 10);
    batch.push_textured_quad(ImVec2(20, 0), ImVec2(0, 0), ImVec2(21, 0), ImVec2(1, 0), ImVec2(21, 1), ImVec2(1, 1),
                             ImVec2(20, 1), ImVec2(0, 1), kColor);
    CHECK(f.list.VtxBuffer.Size == 4);
    CHECK(batch.counts().vertices == 0);

    batch.flush();
    REQUIRE(f.list.VtxBuffer.Size == 11);
    REQUIRE(f.list.IdxBuffer.Size == 15);
    CHECK(f.list.VtxBuffer[4].pos.x == 10.0f);
    CHECK(f.list.VtxBuffer[4].uv.y == 0.75f);
    CHECK(f.list.VtxBuffer[9].uv.x == 1.0f);
    const ImDrawIdx expected[] = {4, 5, 6, 7, 8, 9, 7, 9, 10};
    CHECK(std::equal(std::begin(expected), std::end(expected), f.list.IdxBuffer.Data + 6));
    CHECK(batch.counts().vertices == 7);
    CHECK(batch.counts().triangles == 3);
}

TEST_CASE("ui_vector_batch: a full batch goes to the list before the next shape") {
    ListFixture f;
    TriangleBatch batch;
    batch.begin(&f.list);
    for (int i = 0; i < kFullBatchVertices / 3; ++i)
        push_unit_tri(batch, 1);
    CHECK(f.list.VtxBuffer.Size == 0);
    push_unit_tri(batch, 2);
    CHECK(f.list.VtxBuffer.Size == kFullBatchVertices);

    // The second full batch does not fit below 65,536, thus the list starts a command with a vertex offset.
    for (int i = 1; i < kFullBatchVertices / 3; ++i)
        push_unit_tri(batch, 2);
    batch.flush();
    CHECK(f.list.VtxBuffer.Size == 2 * kFullBatchVertices);
    REQUIRE(f.list.CmdBuffer.Size == 2);
    CHECK(f.list.CmdBuffer[1].VtxOffset == static_cast<unsigned int>(kFullBatchVertices));
    CHECK(f.list.CmdBuffer[1].ElemCount == static_cast<unsigned int>(kFullBatchVertices));
}

TEST_CASE("ui_vector_batch: a list with no vertex offset keeps the shapes that 16-bit indices can address") {
    static_assert(sizeof(ImDrawIdx) == 2, "ImDrawIdx must remain 16-bit");
    ListFixture f(ImDrawListFlags_None);
    TriangleBatch batch;
    batch.begin(&f.list);
    // 80,000 vertices.
    for (int i = 0; i < 20000; ++i) {
        push_unit_quad(batch, 1);
        if (i % 100 == 99)
            batch.flush();
    }
    CHECK(f.list.VtxBuffer.Size <= 65535);
    CHECK(f.list.VtxBuffer.Size >= 65000);
    CHECK(batch.counts().vertices == static_cast<std::size_t>(f.list.VtxBuffer.Size));
    REQUIRE(f.list.CmdBuffer.Size == 1);
    CHECK(f.list.CmdBuffer[0].VtxOffset == 0u);
    CHECK(*std::max_element(f.list.IdxBuffer.begin(), f.list.IdxBuffer.end()) == f.list.VtxBuffer.Size - 1);
}

TEST_CASE("ui_vector_batch: a shape with a corner that is not finite leaves no vertex") {
    const float inf = std::numeric_limits<float>::infinity();
    ListFixture f;
    TriangleBatch batch;
    batch.begin(&f.list);
    push_unit_tri(batch, inf);
    push_unit_quad(batch, std::numeric_limits<float>::quiet_NaN());
    batch.push_textured_quad(ImVec2(0, -inf), ImVec2(), ImVec2(1, 0), ImVec2(), ImVec2(1, 1), ImVec2(), ImVec2(0, 1),
                             ImVec2(), kColor);
    batch.flush();
    CHECK(f.list.VtxBuffer.Size == 0);
    CHECK(batch.counts().triangles == 0);
}

TEST_CASE("ui_vector_batch: end and rewind drop the waiting shapes, and the counts outlive the list") {
    ListFixture f;
    TriangleBatch batch;
    batch.begin(&f.list);
    push_unit_tri(batch, 0);
    batch.flush();
    const TriangleBatch::Counts earlier = batch.counts();
    push_unit_quad(batch, 0);
    batch.flush();
    push_unit_quad(batch, 0);
    batch.rewind(earlier);
    batch.flush();
    CHECK(f.list.VtxBuffer.Size == 7);
    CHECK(batch.counts().vertices == 3);

    push_unit_tri(batch, 0);
    batch.end();
    CHECK(batch.draw_list() == nullptr);
    CHECK(f.list.VtxBuffer.Size == 7);
    CHECK(batch.counts().triangles == 1);

    // A batch with no list counts and draws nothing.
    batch.begin(nullptr);
    CHECK(batch.counts().triangles == 0);
    CHECK(batch.fringe_scale() == 1.0f);
    CHECK(batch.white_uv().x == 0.0f);
    push_unit_quad(batch, 0);
    batch.flush();
    CHECK(batch.counts().vertices == 4);
    CHECK(batch.counts().triangles == 2);
}
