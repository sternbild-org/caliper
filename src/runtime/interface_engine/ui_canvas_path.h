// The canvas path records geometry for a new projection in a plot or scene.
// The piece thread owns the path. The caller selects the scope and checks backend errors.
// Invalid coordinates raise a Luau error.
#pragma once

#include "runtime/interface_engine/ui_gestures.h"

#include "lua.h"

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace caliper_ui {

class UiBackend;

class UiCanvasPath {
public:
    struct RecordedPathCmd {
        enum class Kind {
            MoveTo,
            LineTo,
            QuadTo,
            CubicTo,
            Arc,
            ClosePath,
        };
        Kind kind = Kind::MoveTo;
        UiCoordSpace space = UiCoordSpace::Pixels;
        double x0 = 0.0;
        double y0 = 0.0;
        double z0 = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
        double z1 = 0.0;
        double x2 = 0.0;
        double y2 = 0.0;
        double z2 = 0.0;
        bool has_z0 = false;
        bool has_z1 = false;
        bool has_z2 = false;
        bool ccw = false;
    };

    void reset();
    std::size_t bytes() const { return recorded_path.size() * sizeof(RecordedPathCmd); }
    std::optional<UiCoordSpace> explicit_space() const { return path_explicit_space; }
    std::optional<std::pair<float, float>> center() const;
    bool add(lua_State* state, UiBackend& backend, RecordedPathCmd cmd, UiCoordSpace space,
             bool record, std::string* err);
    bool materialize(lua_State* state, UiBackend& backend, UiCoordSpace target_space,
                     std::optional<double> opt_z, bool explicit_projection, std::string* err);

private:
    void expand_path_bounds(float px, float py);
    void append(RecordedPathCmd cmd);
    bool emit(lua_State* state, UiBackend& backend, const RecordedPathCmd& cmd, UiCoordSpace space,
              double default_z, bool* has_open_subpath, std::string* err);
    bool emit_arc(lua_State* state, UiBackend& backend, UiCoordSpace space,
                  double cx, double cy, double z, double r, double a0, double a1, bool ccw,
                  bool* has_open_subpath, std::string* err);

    bool path_has_bounds = false;
    float path_min_x = 0.0f;
    float path_max_x = 0.0f;
    float path_min_y = 0.0f;
    float path_max_y = 0.0f;

    std::vector<RecordedPathCmd> recorded_path;
    bool recorded_path_has_open_subpath = false;
    bool path_has_geometry = false;
    std::optional<UiCoordSpace> path_materialized_space;
    double path_materialized_z = 0.0;
    std::optional<UiCoordSpace> path_explicit_space;
    double path_explicit_z = 0.0;
};

std::pair<float, float> map_canvas_point(
    lua_State* state,
    UiBackend& backend,
    UiCoordSpace space,
    double x,
    double y,
    double z,
    const char* what);

}  // namespace caliper_ui
