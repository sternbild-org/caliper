// A batch sends triangles to a draw list and respects its index width.
#include "runtime/interface_engine/ui_vector_batch.h"

#include "runtime/interface_engine/ui_vector.h"
#include "runtime/interface_engine/ui_vector_path.h"
#include "support/interface_engine/vector_surface.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cstddef>
#include <limits>
#include <vector>

using vector_test::HeadlessVectorImGui;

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

TEST_CASE("ui_vector_batch: end drops the waiting shapes, and the counts outlive the list") {
    ListFixture f;
    TriangleBatch batch;
    batch.begin(&f.list);
    push_unit_tri(batch, 0);
    batch.flush();
    push_unit_quad(batch, 0);
    batch.end();
    CHECK(batch.draw_list() == nullptr);
    CHECK(f.list.VtxBuffer.Size == 3);
    CHECK(batch.counts().vertices == 3);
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

TEST_CASE("ui_vector: high-primitive scaling (>250k vertices) with 16-bit ImDrawIdx VtxOffset splitting") {
    static_assert(sizeof(ImDrawIdx) == 2, "ImDrawIdx must remain 16-bit for ABI compatibility");

    HeadlessVectorImGui env(true);
    ImDrawList* dl = env.begin_window();
    REQUIRE((dl->Flags & ImDrawListFlags_AllowVtxOffset) != 0);

    caliper_ui::VectorSurface surface;
    caliper_ui::VectorPointerScreen ptr;
    surface.begin(dl, ImVec2(0, 0), ImVec2(1280, 720), ImVec2(0, 0), ptr);

    const int base_vtx = dl->VtxBuffer.Size;

    // Emit 32,768 anti-aliased rectangles (~12+ vertices each -> > 390,000 vertices).
    caliper_ui::FillOptions opts;
    opts.anti_aliased = true;
    for (int i = 0; i < 32768; ++i) {
        const float x = static_cast<float>((i % 256) * 4);
        const float y = static_cast<float>((i / 256) * 4);
        surface.rect_filled(x, y, 3.0f, 3.0f, IM_COL32(180, 200, 255, 255), opts);
    }
    CHECK_FALSE(surface.has_error());
    CHECK(surface.primitives_emitted() == 32768);
    CHECK(surface.vertices_emitted() > 250000);
    CHECK((dl->VtxBuffer.Size - base_vtx) > 250000);

    // Verify CmdBuffer split VtxOffset across multiple commands with zero 16-bit wraparound.
    std::vector<unsigned int> distinct_vtx_offsets;
    for (int c = 0; c < dl->CmdBuffer.Size; ++c) {
        const ImDrawCmd& cmd = dl->CmdBuffer[c];
        if (cmd.ElemCount == 0)
            continue;
        if (distinct_vtx_offsets.empty() || distinct_vtx_offsets.back() != cmd.VtxOffset)
            distinct_vtx_offsets.push_back(cmd.VtxOffset);

        REQUIRE(cmd.VtxOffset < static_cast<unsigned int>(dl->VtxBuffer.Size));
        const unsigned int max_valid_local =
            static_cast<unsigned int>(dl->VtxBuffer.Size) - cmd.VtxOffset;
        REQUIRE(cmd.IdxOffset + cmd.ElemCount <= static_cast<unsigned int>(dl->IdxBuffer.Size));

        unsigned int cmd_max_idx = 0;
        for (unsigned int k = 0; k < cmd.ElemCount; ++k) {
            const unsigned int idx = dl->IdxBuffer[static_cast<int>(cmd.IdxOffset + k)];
            CHECK(idx < max_valid_local);
            if (idx > cmd_max_idx)
                cmd_max_idx = idx;
        }
        CHECK(cmd_max_idx < 65536u);
    }
    CHECK(distinct_vtx_offsets.size() >= 4);
    for (std::size_t i = 1; i < distinct_vtx_offsets.size(); ++i)
        CHECK(distinct_vtx_offsets[i] > distinct_vtx_offsets[i - 1]);

    surface.finish();
    env.end_window();
}

TEST_CASE("ui_vector: a stroke fills one batch of 49152 vertices exactly, and a longer one crosses into the next batch") {
    static_assert(sizeof(ImDrawIdx) == 2, "ImDrawIdx must remain 16-bit");

    // Exact 49,152 vertices of one batch, and a split in one stroke at 49,152 of 49,348 vertices, with AllowVtxOffset.
    HeadlessVectorImGui env(true);
    ImDrawList* dl = env.begin_window();
    caliper_ui::VectorSurface surface;
    caliper_ui::VectorPointerScreen ptr;
    surface.begin(dl, ImVec2(0, 0), ImVec2(1280, 720), ImVec2(0, 0), ptr);

    caliper_ui::StrokeOptions sopts;
    sopts.cap = caliper_ui::LineCap::Round;
    sopts.anti_aliased = false;

    // 256 single-point round dots at radius 2000 -> 256 * 64 tris = 16,384 tris = 49,152 verts exact.
    surface.begin_path();
    for (std::size_t i = 0; i < 256u; ++i)
        REQUIRE(surface.move_to(static_cast<float>(i), 10.0f));
    const int v0 = dl->VtxBuffer.Size;
    surface.stroke(IM_COL32(255, 255, 255, 255), 4000.0f, sopts);
    CHECK(surface.vertices_emitted() == 49152);
    CHECK(surface.triangles_emitted() == 16384);
    CHECK(dl->VtxBuffer.Size - v0 == 49152);

    // 255 dots (48,960 verts) + 1 segment with two 64-step caps (192 + 192 + 4) crosses 49,152 mid-call.
    surface.begin_path();
    for (std::size_t i = 0; i < 255; ++i)
        REQUIRE(surface.move_to(static_cast<float>(i), 20.0f));
    REQUIRE(surface.move_to(300.0f, 20.0f));
    REQUIRE(surface.line_to(350.0f, 20.0f));
    const std::size_t verts_before = surface.vertices_emitted();
    const std::size_t tris_before = surface.triangles_emitted();
    const int v1 = dl->VtxBuffer.Size;
    surface.stroke(IM_COL32(255, 255, 255, 255), 4000.0f, sopts);
    CHECK(surface.vertices_emitted() - verts_before == 49348);
    CHECK(surface.triangles_emitted() - tris_before == 16450);
    CHECK(dl->VtxBuffer.Size - v1 == 49348);

    for (int c = 0; c < dl->CmdBuffer.Size; ++c) {
        const ImDrawCmd& cmd = dl->CmdBuffer[c];
        if (cmd.ElemCount == 0)
            continue;
        REQUIRE(cmd.VtxOffset < static_cast<unsigned int>(dl->VtxBuffer.Size));
        const unsigned int local_limit = static_cast<unsigned int>(dl->VtxBuffer.Size) - cmd.VtxOffset;
        for (unsigned int k = 0; k < cmd.ElemCount; ++k) {
            const unsigned int idx = dl->IdxBuffer[static_cast<int>(cmd.IdxOffset + k)];
            CHECK(idx < local_limit);
            CHECK(idx < 65536u);
        }
    }
    surface.finish();
    env.end_window();
}

TEST_CASE("ui_vector: a list with no vertex offset keeps the rectangles that 16-bit indices can address") {
    // AllowVtxOffset clear -> clamps cleanly at <= 65535 vertices.
    HeadlessVectorImGui env(false);
    ImDrawList* dl = env.begin_window();
    REQUIRE((dl->Flags & ImDrawListFlags_AllowVtxOffset) == 0);

    caliper_ui::VectorSurface surface;
    caliper_ui::VectorPointerScreen ptr;
    surface.begin(dl, ImVec2(0, 0), ImVec2(1280, 720), ImVec2(0, 0), ptr);

    const int vtx_before = dl->VtxBuffer.Size;
    caliper_ui::FillOptions opts;
    opts.anti_aliased = false;
    // 20,000 non-AA rects = 80,000 attempted vertices (> 65,535).
    for (int i = 0; i < 20000; ++i) {
        surface.rect_filled(10.0f, 10.0f, 4.0f, 4.0f, IM_COL32(200, 220, 255, 255), opts);
    }
    CHECK_FALSE(surface.has_error());
    CHECK(dl->_VtxCurrentIdx <= 65535u);
    CHECK(dl->VtxBuffer.Size <= 65535);
    CHECK(dl->VtxBuffer.Size >= 65000);
    CHECK(surface.vertices_emitted() == static_cast<std::size_t>(dl->VtxBuffer.Size - vtx_before));

    for (int c = 0; c < dl->CmdBuffer.Size; ++c) {
        const ImDrawCmd& cmd = dl->CmdBuffer[c];
        CHECK(cmd.VtxOffset == 0u);
        REQUIRE(cmd.IdxOffset + cmd.ElemCount <= static_cast<unsigned int>(dl->IdxBuffer.Size));
        for (unsigned int k = 0; k < cmd.ElemCount; ++k) {
            const unsigned int idx = dl->IdxBuffer[static_cast<int>(cmd.IdxOffset + k)];
            CHECK(idx < static_cast<unsigned int>(dl->VtxBuffer.Size));
            CHECK(idx < 65536u);
        }
    }
    surface.finish();
    env.end_window();
}
