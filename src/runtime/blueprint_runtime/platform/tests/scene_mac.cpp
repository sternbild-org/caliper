#include "runtime/blueprint_runtime/platform/tests/scene.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/blueprint_offscreen.h"
#include "compute/gfx/metal_backend.h"
#include "gpu/shaders/generated/programs_metal.h"

namespace blueprint_test {
using namespace caliper_host;
bool attach_scene(BlueprintRuntime& rt, BlueprintOffscreen* c) {
    rt.set_scene_layer([dev = c->native_device(), q = c->native_queue()](
                           std::unique_ptr<caliper_gfx::Backend>* owned,
                           caliper_gfx::Backend** gfx,
                           const caliper_gfx::ProgramDesc** programs,
                           std::string* err) {
        *owned = caliper_gfx::make_metal_backend(dev, q);
        if (!*owned) {
            if (err) *err = "no Metal backend";
            return false;
        }
        *gfx = owned->get();
        *programs = caliper_gfx::shaders::kMetalPrograms;
        return true;
    });
    return true;
}
}
