// camera_defaults.h: the default camera of the 3-D views, defined once for the live points view
// (live/live_views_state.h: kCamAz, kCamEl, kCamFit) and the scene core's orbit (camera.h), so
// that a scene opens exactly as caliper.points opens a cloud (design/scenes.md, "The starting
// camera"). The TypeScript points view writes the same values out (sdk/js/views/camera.ts,
// CAMERA).
#pragma once
#include "protocol/limits.gen.h"

namespace caliper_scene {

// A three-quarter view: the azimuth and the elevation in radians (54.431 and 24.064 degrees), and
// the distance that fits the data's bounding sphere into the narrower field of view, times this
// margin, which leaves room for the points view's box labels.
inline constexpr double kDefaultAzimuth = 0.95;
inline constexpr double kDefaultElevation = 0.42;
inline constexpr double kDefaultFitMargin = 1.15;

// Match the two-point tolerance of Caliper JS in CSS pixels. Use the maximum
// travel because a return to the press point must not undo an earlier drag.
// The pointer reports squared distance, so compare it to the squared limit.
inline constexpr float kCameraClickTolerance = caliper_limits::kCameraClickTolerancePt;
inline bool camera_press_is_click(float max_distance_sqr) {
    return max_distance_sqr <= kCameraClickTolerance * kCameraClickTolerance;
}

}  // namespace caliper_scene
