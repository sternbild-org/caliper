// Panel Chrome places live windows, draws their headers and reports their data areas.
// Each panel owns its placement and geometry on the frame thread.
// The grid takes priority. A new panel has no geometry until its first draw.
// The panel store owns the payload. Numeric plots own the plot switches.
#pragma once

#include "runtime/ui/sternbild_theme.h"

#include <caliper/embed.h>
#include <imgui.h>

#include <array>
#include <cstddef>
#include <string>

struct CaliperLiveViewsState;

namespace caliper_live_views {

struct View;

// The frame thread copies only the placement to a replacement panel.
// The first draw supplies the geometry for the host and the input driver.
class PanelChrome {
public:
    void inherit_placement(const PanelChrome& previous);
    void prepare_window(CaliperCore* core, ImVec2 content);

    void report(ImVec2 origin, ImVec2 size, std::array<double, 4> window = {}, bool y_down = false);
    void report_scene(ImVec2 origin, ImVec2 size, std::string text);
    void set_scale_bar(ImVec2 min, ImVec2 max);

    // Where the view drew its data last frame, for tests and the page host:
    // area in screen units (x, y, w, h) and the data window it shows
    // (x0, x1, y0, y1: columns and rows for a heatmap, rows growing down).
    bool   geo_valid = false;
    float  geo_area[4] = {};
    double geo_window[4] = {};
    bool   geo_ydown = false;
    std::string geo_text;   // more of it in words (a scene's camera), for the UI driver's `where`
    float  geo_bar[4] = {}; // a scene's scale bar band (x0, y0, x1, y1) in screen units; zero when not drawn

    // Windowed layout (first placement tiles like the v1.2 views).
    bool  placed = false;
    float pos_x = 0.0f, pos_y = 0.0f, size_x = 0.0f, size_y = 0.0f;
};

enum Tool : unsigned { kToolPause = 1, kToolLog = 2, kToolFollow = 4, kToolRotate = 8, kToolUp = 16, kToolDisplay = 32 };

// The popup of a scene view's "display" tool (draw_scene opens its content).
constexpr const char* kSceneDisplayMenu = "##caliper.scene.display";

inline const ImU32 kSelLine = sternbild::col::bronze;   // as the browser views
inline const ImU32 kSelFill = sternbild::with_alpha(sternbild::col::bronze, 41);
inline const ImU32 kSelText = kSelLine;

// ImGui sizes a face by its line height, CSS by its em: the house mono,
// Source Code Pro, is 1.257 em from ascent to descent, so CSS 10.5 px is
// 13.2 ImGui px (sternbild_fonts.h sizes it alike: 15 for CSS 11.9).
constexpr float kMonoEm = 1.257f;

std::string window_label(const View& v);
ImFont* mono_face();
bool begin_window(CaliperCore* core, View& v, ImVec2 content);
std::string fit_text(const std::string& s, float width);
void draw_header(CaliperCore* core, CaliperLiveViewsState* S, View& v, unsigned tools);
float under_header(CaliperCore* core, CaliperLiveViewsState* S, View& v);
void debug_line(const CaliperCore* core, const std::string& text);
void telemetry(char* buf, size_t cap, const CaliperLiveViewsState* S, const View& v);

// The text of a view's header after its name ("1,000 points  3-D  10 classes"), as the header draws it.
std::string info_text(const CaliperCore* core, const View& v);

}  // namespace caliper_live_views
