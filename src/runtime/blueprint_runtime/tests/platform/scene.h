// Provides an offscreen scene layer for blueprint gesture tests.
#pragma once

namespace caliper_host {
class BlueprintRuntime;
class BlueprintOffscreen;
}

namespace blueprint_test {
// Return true if the offscreen fixture supplies a scene layer for gesture checks.
bool attach_scene(caliper_host::BlueprintRuntime& runtime, caliper_host::BlueprintOffscreen* canvas);
}
