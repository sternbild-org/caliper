// The frame thread checks the live demo capabilities and selects the
// session on the existing stream. Neither operation keeps session state.
#include "app/platform/desktop.h"
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_net_source.h"
#include "runtime/live/stream_url.h"

namespace caliper_host {
bool supports_live_interpretation(CaliperCore* core) {
    auto* net = dynamic_cast<caliper_live::NetSource*>(caliper_live_stream(core));
    return net && net->programs_ready(nullptr) && net->supports_interpretation();
}

std::string session_link(const std::string& url, const std::string& session) {
    caliper_live::StreamUrl link;
    std::string why;
    if (!caliper_live::parse_stream_url(url, &link, &why)) return {};
    return link.ws_url + "&session=" + session;
}
}  // namespace caliper_host
