// Convert pointer coordinates and zoom shortcuts between GLFW and ImGui.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

namespace {

void zoom_shortcuts(sternbild::DesktopZoom& zoom) {
    // ImGui maps Command to Ctrl on macOS. The main keyboard's plus
    // sign is Shift+Equal. Exact chords leave unmodified text and tabs alone.
    auto pressed = [](ImGuiKey key) { return ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | key); };
    if (pressed(ImGuiKey_0) || pressed(ImGuiKey_Keypad0))
        zoom.half_steps = zoom.default_steps;
    else if (pressed(ImGuiKey_Equal) || ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Equal) ||
             pressed(ImGuiKey_KeypadAdd) || pressed(ImGuiKey_KeypadEqual))
        zoom.half_steps = std::min(zoom.maximum, zoom.half_steps + 1);
    else if (pressed(ImGuiKey_Minus) || pressed(ImGuiKey_KeypadSubtract))
        zoom.half_steps = std::max(zoom.minimum, zoom.half_steps - 1);
}

// GLFW reports window points. ImGui uses logical positions for all hit
// tests. Keep the original point between polls, even if the pointer stays
// still through several zoom changes. ImGui floors its copy each frame.
struct WindowPointer {
    ImVec2 native = ImVec2(-FLT_MAX, -FLT_MAX);
    ImVec2 units = ImVec2(1.0f, 1.0f);
    ImU32 next_event = 0;

    void before_poll(ImGuiIO& io) {
        // GLFW also uses MousePos to suppress duplicates and to warp the cursor.
        if (!ImGui::IsMousePosValid(&io.MousePos)) return;
        if (io.WantSetMousePos) native = ImVec2(io.MousePos.x / units.x, io.MousePos.y / units.y);
        io.MousePos = native;
    }

    void before_frame(ImGuiContext& ctx, ImVec2 next) {
        ImGuiIO& io = ctx.IO;
        const bool present = ImGui::IsMousePosValid(&io.MousePos);
        const bool known = ImGui::IsMousePosValid(&native);
        const ImVec2 logical = known ? ImVec2(native.x * next.x, native.y * next.y) : native;
        if (present) io.MousePos = logical;
        if (known && (units.x != next.x || units.y != next.y)) {
            // Keep the exact drag distance before this frame's events. Scaling
            // a rounded origin can move it even when the pointer stays still.
            const ImVec2 previous = ctx.MouseLastValidPos;
            ctx.MouseLastValidPos = ImFloor(logical);
            if (present) io.MousePosPrev = ctx.MouseLastValidPos;
            for (int b = 0; b < ImGuiMouseButton_COUNT; ++b) {
                ImVec2& origin = io.MouseClickedPos[b];
                if (!ImGui::IsMousePosValid(&origin)) continue;
                if (io.MouseDown[b]) {
                    origin.x += ctx.MouseLastValidPos.x - previous.x;
                    origin.y += ctx.MouseLastValidPos.y - previous.y;
                } else {
                    origin = ImVec2(origin.x * (next.x / units.x), origin.y * (next.y / units.y));
                }
            }
        }
        units = next;
        next_event = ctx.InputEventsNextEventId;
        for (auto& event : ctx.InputEventsQueue) {
            if (event.Type != ImGuiInputEventType_MousePos) continue;
            auto& p = event.MousePos;
            if (p.PosX == -FLT_MAX || p.PosY == -FLT_MAX) continue;
            p.PosX *= units.x;
            p.PosY *= units.y;
        }
    }

    void after_frame(ImGuiContext& ctx) {
        // AddMousePosEvent records whole window points. Restore any events
        // that ImGui deferred, before the next poll appends to the queue.
        auto point = [this](const ImGuiInputEventMousePos& p) {
            if (p.PosX == -FLT_MAX || p.PosY == -FLT_MAX) return ImVec2(p.PosX, p.PosY);
            return ImVec2(std::round(p.PosX / units.x), std::round(p.PosY / units.y));
        };
        for (int i = ctx.InputEventsTrail.Size - 1; i >= 0; --i) {
            const auto& event = ctx.InputEventsTrail[i];
            if (event.Type != ImGuiInputEventType_MousePos) continue;
            // Retain the last window point for a held press outside the window.
            if (ImGui::IsMousePosValid(&ctx.IO.MousePos)) native = point(event.MousePos);
            break;
        }
        for (auto& event : ctx.InputEventsQueue) {
            if (event.EventId == next_event) break;  // New events already use window points.
            if (event.Type != ImGuiInputEventType_MousePos) continue;
            const ImVec2 p = point(event.MousePos);
            event.MousePos.PosX = p.x;
            event.MousePos.PosY = p.y;
        }
    }
};

}  // namespace
