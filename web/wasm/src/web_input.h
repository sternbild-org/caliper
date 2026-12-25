// web_input.h: the ImGui platform side of the browser's views: the canvas
// size and the device pixel ratio, pointer, wheel, keyboard and focus input,
// and the mouse cursor. Every listener sits on this instance's own canvas
// (Module.canvas), with pointer capture for drags, so several instances on
// one page never see each other's input. Keys reach an instance only while
// its canvas has focus; a click gives it focus.
#pragma once

namespace caliper_web {

// Adds the listeners. Call once after the ImGui context exists. The instrument page mirrors the app window, thus with
// `mirrors_app` it draws at the default Interface Size of the app (sternbild::DesktopZoom), and the zoom of the browser
// is its control. Each other page keeps one ImGui unit for one CSS pixel.
void input_install(bool mirrors_app);
// Removes them (the handle's destroy()).
void input_uninstall();

struct FrameSize {
    float css_w = 0.0f, css_h = 0.0f;   // the canvas's CSS box
    int fb_w = 0, fb_h = 0;             // its backing store in device pixels
};

// Before ImGui::NewFrame: sizes the canvas's backing store to its CSS box
// times the device pixel ratio (so nothing is scaled by the browser and text
// is sharp), and sets io.DisplaySize, io.DisplayFramebufferScale and
// io.DeltaTime.
FrameSize input_new_frame();

// The CSS pixels of one ImGui unit, for a place that leaves the module.
struct UnitSize {
    float x = 1.0f, y = 1.0f;
};
UnitSize input_unit_size();

// After ImGui::Render: shows ImGui's mouse cursor on the canvas.
void input_end_frame();

// Counters for the tests: input events handed to ImGui, and the ImGui name
// of the last key pressed ("" when none).
struct InputCounts {
    unsigned pointer = 0, buttons = 0, wheel = 0, keys = 0, chars = 0;
    const char* last_key = "";
};
InputCounts input_counts();

}  // namespace caliper_web
