// The WebSocket frame codec reads and writes headers and applies the payload mask.
#pragma once

#include "protocol/net/ws.h"

namespace caliper_net::ws_frame {

void append_header(Bytes& head, uint8_t op, bool fin, bool masked, size_t length);
void apply_mask(uint8_t* p, size_t n, const uint8_t key[4], size_t pos);
bool valid_close_code(uint16_t code);

struct Header {
    bool fin;
    uint8_t op;
    bool masked;
    uint64_t length;
    size_t key_offset;
};

// The first two bytes give the size of the whole header, including the mask.
size_t header_size(const uint8_t* bytes);
Header decode_header(const uint8_t* bytes);
std::string header_error(const uint8_t* bytes, const Header& header, bool server);

}  // namespace caliper_net::ws_frame
