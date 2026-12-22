#include "runtime/blueprint_runtime/platform/tests/scene.h"

namespace blueprint_test {
// The offscreen scene checks require the Metal device and queue from the canvas.
bool attach_scene(caliper_host::BlueprintRuntime&, caliper_host::BlueprintOffscreen*) {
    return false;
}
}
