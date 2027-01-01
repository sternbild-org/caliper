// The frame thread selects a session on an existing stream. Return an
// empty string if the stream parser rejects the link. Keep no session state.
#include "app/platform/desktop.h"
#include "runtime/live/stream_url.h"

namespace caliper_host {
std::string session_link(const std::string& url, const std::string& session) {
    caliper_live::StreamUrl link;
    std::string why;
    if (!caliper_live::parse_stream_url(url, &link, &why)) return {};
    return link.ws_url + "&session=" + session;
}
}  // namespace caliper_host
