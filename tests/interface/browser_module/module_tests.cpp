// module_tests.cpp: the exports that the test build of the browser module has beside those of the module that
// ships (web/wasm/CMakeLists.txt, target caliper-views-tests).
//
// Each export starts one test on the module's own backend and returns 1 when it started. The test then
// polls its readbacks in an animation frame loop of its own. Its report comes in Module.caliperStats under the key
// of the test, with the errors that WebGPU gave the backend by then in caliperStats.gfxErrors. A test releases its
// scenes and targets before it reports, thus a page can destroy the module after the report.
#include "draw_parity.h"
#include "gfx_selftest.h"
#include "points_parity.h"
#include "scene_parity.h"
#include "scene_selftest.h"

#include "gpu/colormaps/colormap_keys.h"
#include "gpu/shaders/generated/programs_webgpu.h"
#include "module_gpu.h"

#include <emscripten/emscripten.h>
#include <emscripten/html5.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

using caliper_gfx::WebGpuBackend;
using caliper_web::ModuleGpu;

struct Test {
    const char* key;                                      // of its report in Module.caliperStats
    bool (*poll)(WebGpuBackend& b, std::string* report);   // true when the report is ready
    void (*publish)();                                    // the pictures and facts beside the report
    void (*stop)();                                       // releases what the test holds of the backend
};

// Keys are passed as strings so that Closure's property renaming leaves them.
void put(const char* key, const std::string& v) {
    EM_ASM({ (Module["caliperStats"] = Module["caliperStats"] || {})[UTF8ToString($0)] = UTF8ToString($1); }, key,
           v.c_str());
}

void report(const Test& t, const std::string& text) {
    std::string errors;
    if (const ModuleGpu gpu = caliper_web::module_gpu(); gpu.backend)
        for (const std::string& e : gpu.backend->device_errors()) errors += (errors.empty() ? "" : " | ") + e;
    put("gfxErrors", errors);
    put(t.key, text);
}

bool on_frame(double, void* user) {
    const Test& t = *static_cast<const Test*>(user);
    const ModuleGpu gpu = caliper_web::module_gpu();
    if (!gpu.backend) return false;   // the page destroyed the module
    std::string text;
    if (!t.poll(*gpu.backend, &text)) return true;
    t.publish();
    t.stop();
    report(t, text);
    return false;
}

// `begin(gpu, &why)` starts the test's draws. The key of its report is empty while it runs.
template <class Begin>
int start(const Test& t, Begin begin) {
    const ModuleGpu gpu = caliper_web::module_gpu();
    std::string why = "the renderer is not up";
    if (!gpu.backend || !gpu.device || !begin(gpu, &why)) {
        report(t, "fail not started: " + why);
        return 0;
    }
    put(t.key, "");
    emscripten_request_animation_frame_loop(on_frame, const_cast<Test*>(&t));
    return 1;
}

void nothing() {}

// Module.caliperGfxImages = {name: {w, h, data: Uint8Array}}.
void publish_gfx_images() {
    for (const auto& im : caliper_web::gfx_selftest_images())
        EM_ASM({
            var m = Module["caliperGfxImages"] = Module["caliperGfxImages"] || {};
            m[UTF8ToString($0)] = ({"w": $1, "h": $2, "data": HEAPU8.slice($3, $3 + $4)});
        }, im.name.c_str(), im.w, im.h, im.rgba.data(), (int)im.rgba.size());
}

// Module.caliperScenePixels: 256 x 256 RGBA8.
void publish_scene_pixels() {
    const std::vector<uint8_t>& px = caliper_web::scene_selftest_pixels();
    EM_ASM({ Module["caliperScenePixels"] = HEAPU8.slice($0, $0 + $1); }, px.data(), (int)px.size());
}

// Module.caliperDrawParity = {id: {code, message, where, line, column, draws, instances,
// color: Uint8Array, ids: Uint8Array}}. draws and instances are the runtime's draw counts of the
// frame read back (DrawStatus).
void publish_draw_parity() {
    EM_ASM({ Module["caliperDrawParity"] = {}; });
    for (const caliper_web::ParityResult& r : caliper_web::draw_parity_results())
        EM_ASM({
            Module["caliperDrawParity"][UTF8ToString($0)] = ({
                "code": UTF8ToString($1), "message": UTF8ToString($2), "where": UTF8ToString($3),
                "line": $4, "column": $5, "draws": $10, "instances": $11,
                "color": HEAPU8.slice($6, $6 + $7), "ids": HEAPU8.slice($8, $8 + $9)});
        }, r.id.c_str(), r.code.c_str(), r.message.c_str(), r.where.c_str(), (int)r.line, (int)r.column,
           r.color.data(), (int)r.color.size(), r.ids.data(), (int)r.ids.size(), (double)r.draws,
           (double)r.instances);
}

// Module.caliperSceneParity = {facts, color, ids}.
void publish_scene_parity() {
    const caliper_web::SceneParityResult& r = caliper_web::scene_parity_result();
    EM_ASM({
        Module["caliperSceneParity"] = ({"facts": UTF8ToString($0), "color": HEAPU8.slice($1, $1 + $2),
                                         "ids": HEAPU8.slice($3, $3 + $4)});
    }, r.facts.c_str(), r.color.data(), (int)r.color.size(), r.ids.data(), (int)r.ids.size());
}

const Test kGfxSelftest{"gfxSelftest", [](WebGpuBackend& b, std::string* r) { return caliper_web::gfx_selftest_poll(b, r); },
                        publish_gfx_images, nothing};
const Test kSceneSelftest{"sceneSelftest",
                          [](WebGpuBackend& b, std::string* r) { return caliper_web::scene_selftest_poll(b, r); },
                          publish_scene_pixels, caliper_web::scene_selftest_stop};
const Test kDrawParity{"drawParity",
                       [](WebGpuBackend& b, std::string* r) { return caliper_web::draw_parity_poll(b, b.device_errors(), r); },
                       publish_draw_parity, caliper_web::draw_parity_stop};
const Test kSceneParity{"sceneParity",
                        [](WebGpuBackend& b, std::string* r) { return caliper_web::scene_parity_poll(b, r); },
                        publish_scene_parity, caliper_web::scene_parity_stop};
const Test kPointsParity{"pointsParity",
                         [](WebGpuBackend& b, std::string* r) { return caliper_web::points_parity_poll(b, r); }, nothing,
                         caliper_web::points_parity_stop};

}  // namespace

extern "C" {

// The graphics layer's self-test (gfx_selftest.h). Its pictures come in Module.caliperGfxImages.
EMSCRIPTEN_KEEPALIVE int caliper_views_gfx_selftest() {
    return start(kGfxSelftest,
                 [](const ModuleGpu& gpu, std::string* why) { return caliper_web::gfx_selftest_start(*gpu.backend, why); });
}

// The scene row of fixture `name` (scene_selftest.h). Its picture comes in Module.caliperScenePixels.
// caliperStats.sceneFixtures names the fixtures.
EMSCRIPTEN_KEEPALIVE int caliper_views_scene_selftest(const char* name) {
    put("sceneFixtures", caliper_web::scene_selftest_names());
    return start(kSceneSelftest, [name](const ModuleGpu& gpu, std::string* why) {
        return caliper_web::scene_selftest_start(*gpu.backend, caliper_gfx::shaders::kWebgpuPrograms, name ? name : "", why);
    });
}

// The browser's side of the scene comparison (scene_parity.h) from its config JSON: the fixture, the
// switch of the shapes and the points to pick at. Its targets and facts come in Module.caliperSceneParity.
EMSCRIPTEN_KEEPALIVE int caliper_views_scene_parity(const char* config) {
    return start(kSceneParity, [config](const ModuleGpu& gpu, std::string* why) {
        return caliper_web::scene_parity_start(*gpu.backend, caliper_gfx::shaders::kWebgpuPrograms, config ? config : "", why);
    });
}

// The browser's side of the pixel comparison (draw_parity.h) on the fixture that the app's side
// wrote: `frames` (n bytes of length-prefixed PROGRAM and RESOURCE frames) and `plan` (its JSON).
// Its targets come in Module.caliperDrawParity.
EMSCRIPTEN_KEEPALIVE int caliper_views_draw_parity(const uint8_t* frames, int n, const char* plan) {
    return start(kDrawParity, [=](const ModuleGpu& gpu, std::string* why) {
        if (n < 0) return (*why = "the fixture has a negative length", false);
        return caliper_web::draw_parity_start(*gpu.backend, gpu.device, frames, size_t(n), plan ? plan : "", why);
    });
}

// The comparison of initial and replacement points@1 payloads (points_parity.h).
EMSCRIPTEN_KEEPALIVE int caliper_views_points_parity() {
    return start(kPointsParity, [](const ModuleGpu& gpu, std::string* why) {
        if (caliper_web::points_parity_start(*gpu.backend, caliper_gfx::shaders::kWebgpuPrograms, why)) return true;
        caliper_web::points_parity_stop();
        return false;
    });
}

// The colormap keys that this build derives at run time for the range (vmin, vmax), from its own
// CPU reference (src/gpu/colormaps/colormap_keys.h), as the scene views derive them.
// Module.caliperColormapKeys = Uint32Array [flip, key[0], ..., key[256]].
EMSCRIPTEN_KEEPALIVE void caliper_views_colormap_keys(float vmin, float vmax) {
    const caliper_gfx::cmap::Keys k = caliper_gfx::cmap::derive_keys(vmin, vmax);
    uint32_t out[1 + caliper_gfx::cmap::kKeyCount];
    out[0] = k.flip;
    std::memcpy(out + 1, k.key, sizeof k.key);
    EM_ASM({ Module["caliperColormapKeys"] = new Uint32Array(HEAPU8.slice($0, $0 + 4 * $1).buffer); }, out,
           (int)(1 + caliper_gfx::cmap::kKeyCount));
}

}  // extern "C"
