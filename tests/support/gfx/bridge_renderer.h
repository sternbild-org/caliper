// A single-threaded bridge fixture owns the most recent upload and records
// device calls. A released texture cannot receive an update.
#pragma once

#include "runtime/renderer/host_renderer.h"
#include <unordered_map>

namespace caliper_test {

class StubRenderer : public caliper_host::HostRenderer {
public:
    // A host renderer accepts uploads only. A direct path needs both the
    // device identity and the import mechanism of the simulated backend.
    explicit StubRenderer(CaliperDeviceKind device = CALIPER_DEV_CPU, unsigned imports = 0)
        : device_(device), imports_(imports) {}

    bool init(GLFWwindow*) override { return true; }
    void new_frame() override {}
    void render(int, int) override {}
    void shutdown() override {}
    const char* name() const override { return "stub"; }
    CaliperDeviceKind interop_device() const override { return device_; }
    unsigned tensor_imports() const override { return imports_; }
    void window_hints() override {}

    uint64_t tex_create_rgba8(int w, int h) override {
        if (w <= 0 || h <= 0) return 0;
        uint64_t id = next_id_++;
        created_[id] = {w, h};
        return id;
    }
    bool tex_upload_rgba8(uint64_t tex, const void* data, int w, int h) override {
        if (created_.find(tex) == created_.end() || data == nullptr) return false;
        last_upload_id = tex;
        last_upload.assign((const uint8_t*)data,
                           (const uint8_t*)data + (size_t)w * h * 4);
        ++upload_count;
        return true;
    }
    void tex_release(uint64_t tex) override { created_.erase(tex); ++release_count; }
    uint64_t tex_imtexture_id(uint64_t tex) override { return tex; }

    bool tex_update_from_device(uint64_t tex, const CaliperTensor&,
                                const uint32_t* lut, float, float) override {
        if (created_.find(tex) == created_.end()) return false;
        ++device_count;
        last_device_lut = lut;
        return device_return;
    }

    // knobs / observations
    bool device_return = true;
    int  upload_count = 0;
    int  device_count = 0;
    int  release_count = 0;
    uint64_t last_upload_id = 0;
    std::vector<uint8_t> last_upload;
    const uint32_t* last_device_lut = nullptr;

private:
    CaliperDeviceKind device_;
    unsigned imports_;
    uint64_t next_id_ = 1;  // the bridge reserves zero for failure
    struct WH { int w, h; };
    std::unordered_map<uint64_t, WH> created_;
};

}  // namespace caliper_test
