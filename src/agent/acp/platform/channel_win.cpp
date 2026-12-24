#include <agent/acp/jsonrpc.h>

#include "protocol/caliper_codes.gen.h"

namespace caliper_builder::acp {
ChannelPair make_pipe_channel_pair() {
    ChannelPair pair;
    pair.error = {caliper_codes::kProcessUnsupported, "In-process pipes are not implemented on Windows yet."};
    return pair;
}

}  // namespace caliper_builder::acp
