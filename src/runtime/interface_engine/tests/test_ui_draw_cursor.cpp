#include "runtime/interface_engine/ui_draw_cursor.h"

#include <doctest/doctest.h>
#include <imgui_internal.h>

#include <cstring>

namespace {

using caliper_ui::DrawListCursor;

// A draw list works without a context, a window or a font.
struct ListFixture {
    ImDrawListSharedData shared;
    ImDrawList list{&shared};

    ListFixture() {
        shared.ClipRectFullscreen = ImVec4(-1000, -1000, 1000, 1000);
        list._ResetForNewFrame();
        list.PushTexture(ImTextureRef(static_cast<ImTextureID>(1)));
        list.PushClipRect(ImVec2(0, 0), ImVec2(100, 100));
    }

    void draw(float at) {
        list.PrimReserve(6, 4);
        list.PrimRect(ImVec2(at, at), ImVec2(at + 1, at + 1), ~0u);
    }
};

bool same_command(const ImDrawCmd& a, const ImDrawCmd& b) {
    return std::memcmp(&a.ClipRect, &b.ClipRect, sizeof(ImVec4)) == 0 && a.TexRef == b.TexRef &&
           a.VtxOffset == b.VtxOffset && a.IdxOffset == b.IdxOffset && a.ElemCount == b.ElemCount;
}

}  // namespace

TEST_CASE("ui_draw_cursor: restore drops what was drawn after capture, and the next shape continues there") {
    ListFixture f;
    f.draw(10);
    const ImDrawCmd tail = f.list.CmdBuffer.back();
    const DrawListCursor cursor = DrawListCursor::capture(f.list);

    // The clip and the texture add commands, and the vertices make the buffers move.
    f.list.PushClipRect(ImVec2(20, 20), ImVec2(40, 40));
    f.draw(20);
    f.list.PushTexture(ImTextureRef(static_cast<ImTextureID>(2)));
    for (int i = 0; i < 1000; ++i)
        f.draw(30);
    REQUIRE(f.list.CmdBuffer.Size > 1);

    cursor.restore(f.list);
    CHECK(f.list.VtxBuffer.Size == 4);
    CHECK(f.list.IdxBuffer.Size == 6);
    CHECK(f.list._ClipRectStack.Size == 1);
    CHECK(f.list._TextureStack.Size == 1);
    REQUIRE(f.list.CmdBuffer.Size == 1);
    CHECK(same_command(f.list.CmdBuffer.back(), tail));

    f.draw(50);
    CHECK(f.list.CmdBuffer.Size == 1);
    CHECK(f.list.CmdBuffer.back().ElemCount == 12);
    CHECK(f.list.VtxBuffer[4].pos.x == 50.0f);
    CHECK(f.list.IdxBuffer[6] == 4);
}

TEST_CASE("ui_draw_cursor: a list that lost its clip after capture keeps the clip that it has") {
    ListFixture f;
    f.list.PushClipRect(ImVec2(20, 20), ImVec2(40, 40));
    f.draw(20);
    const DrawListCursor cursor = DrawListCursor::capture(f.list);
    f.list.PopClipRect();
    f.draw(30);

    cursor.restore(f.list);
    CHECK(f.list._ClipRectStack.Size == 1);
    CHECK(f.list._CmdHeader.ClipRect.x == 0.0f);
    CHECK(f.list.CmdBuffer.back().ClipRect.x == 0.0f);

    f.list.PopClipRect();
    cursor.restore(f.list);
    CHECK(f.list._ClipRectStack.Size == 0);
    CHECK(f.list._CmdHeader.ClipRect.x == -1000.0f);
}

TEST_CASE("ui_draw_cursor: an empty list becomes empty again") {
    ImDrawListSharedData shared;
    ImDrawList list(&shared);
    const DrawListCursor cursor = DrawListCursor::capture(list);
    list.AddDrawCmd();
    list.PrimReserve(3, 3);
    cursor.restore(list);
    CHECK(list.CmdBuffer.Size == 0);
    CHECK(list.VtxBuffer.Size == 0);
    CHECK(list._VtxWritePtr == nullptr);
}
