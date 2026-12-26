// The WebSocket frame codec reads and writes headers and applies the payload mask.
#include "protocol/net/ws_frame.h"

#include <cstring>

namespace caliper_net::ws_frame {

void append_header(Bytes& head, uint8_t op, bool fin, bool masked, size_t len) {
    head.push_back(uint8_t((fin ? 0x80 : 0) | op));
    const uint8_t mbit = masked ? 0x80 : 0;
    if (len < 126) {
        head.push_back(uint8_t(mbit | len));
    } else if (len <= 0xffff) {
        head.push_back(uint8_t(mbit | 126));
        head.push_back(uint8_t(len >> 8));
        head.push_back(uint8_t(len));
    } else {
        head.push_back(uint8_t(mbit | 127));
        for (int i = 7; i >= 0; --i) head.push_back(uint8_t((uint64_t)len >> (8 * i)));
    }
}

// XOR `n` bytes with the 4-byte key, starting at key position `pos`.
void apply_mask(uint8_t* p, size_t n, const uint8_t key[4], size_t pos) {
    size_t i = 0;
    // Byte-wise until the key phase is 0, then 8 bytes at a time.
    while (i < n && ((pos + i) & 3) != 0) { p[i] ^= key[(pos + i) & 3]; ++i; }
    uint64_t k8;
    uint8_t kk[8] = {key[0], key[1], key[2], key[3], key[0], key[1], key[2], key[3]};
    std::memcpy(&k8, kk, 8);
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        std::memcpy(&w, p + i, 8);
        w ^= k8;
        std::memcpy(p + i, &w, 8);
    }
    for (; i < n; ++i) p[i] ^= key[(pos + i) & 3];
}

bool valid_close_code(uint16_t c) {
    if (c >= 3000 && c <= 4999) return true;
    return c == 1000 || c == 1001 || c == 1002 || c == 1003 || (c >= 1007 && c <= 1011);
}

size_t header_size(const uint8_t* bytes) {
    const uint8_t len7 = bytes[1] & 0x7f;
    const bool masked = (bytes[1] & 0x80) != 0;
    return 2 + (len7 == 126 ? 2 : len7 == 127 ? 8 : 0) + (masked ? 4 : 0);
}

Header decode_header(const uint8_t* bytes) {
    const uint8_t b0 = bytes[0], b1 = bytes[1];
    const uint8_t len7 = b1 & 0x7f;
    const bool masked = (b1 & 0x80) != 0;
    const bool fin = (b0 & 0x80) != 0;
    const uint8_t op = b0 & 0x0f;
    uint64_t len = len7;
    size_t pos = 2;
    if (len7 == 126) {
        len = (uint64_t(bytes[2]) << 8) | bytes[3];
        pos = 4;
    } else if (len7 == 127) {
        len = 0;
        for (int i = 0; i < 8; ++i) len = (len << 8) | bytes[2 + i];
        pos = 10;
    }
    return {fin, op, masked, len, pos};
}

std::string header_error(const uint8_t* bytes, const Header& header, bool server) {
    if (bytes[0] & 0x70) return "reserved bits set (no extension was agreed)";
    const uint8_t op = header.op;
    if (!(op == 0 || op == 1 || op == 2 || op == 8 || op == 9 || op == 10))
        return "unknown opcode " + std::to_string(op);
    if (header.masked != server) return server ? "a client frame without a mask" : "a masked server frame";
    if ((bytes[1] & 0x7f) == 127 && (header.length >> 63)) return "bad payload length";
    if (op >= 0x8 && (!header.fin || header.length > 125)) return "a fragmented or long control frame";
    return {};
}

}  // namespace caliper_net::ws_frame
