// A frame-thread texture claim retains GPU work until completion. Hover reads
// a private copy or the buffer that the tensor view still owns. Apply reports
// a refusal through why and leaves the previous claim in place.
#pragma once

#include "caliper/live_views.h"

#include <cstdint>
#include <string>
#include <vector>

namespace caliper_embed_views { struct TensorView; }
namespace caliper_host { class HostRenderer; }

namespace caliper_live_views {

struct View;
caliper_embed_views::TensorView* find_v12(CaliperCore* core, const std::string& name);

class TexturePayload {
public:
    bool apply(CaliperCore* core, View& v, const CaliperLiveSnapshot& s, std::string* why);
    void adopt_slot(void* slot, const uint8_t* pixels);
    const uint8_t* source() const { return tex_cpu; }
    const uint8_t* pixels(const caliper_embed_views::TensorView& view) const;

    bool owns_view() const { return owns_v12; }
    void disown() { owns_v12 = false; }
    bool read_done() const { return pending.empty(); }
    void poll(caliper_host::HostRenderer& renderer);
    void release_handles(caliper_host::HostRenderer* renderer);
    void remove(CaliperCore* core, const std::string& name);

private:
    bool owns_v12 = false;
    std::vector<void*> pending;
    void* tex_buf = nullptr;
    const uint8_t* tex_cpu = nullptr;
    std::vector<uint8_t> tex_copy;
};

}  // namespace caliper_live_views
