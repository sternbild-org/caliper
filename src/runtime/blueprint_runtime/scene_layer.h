// Where the scene of a panel's entities draws: a function that makes a backend of the graphics layer and gives its
// table of generated programs (live_views_scene.h, open_layer). `gfx` is a shared backend, or the one in `owned`.
#pragma once

#include <functional>
#include <memory>
#include <string>

namespace caliper_gfx {
class Backend;
struct ProgramDesc;
}  // namespace caliper_gfx

namespace caliper_host {

using SceneLayer = std::function<bool(std::unique_ptr<caliper_gfx::Backend>* owned, caliper_gfx::Backend** gfx,
                                      const caliper_gfx::ProgramDesc** programs, std::string* why)>;

}  // namespace caliper_host
