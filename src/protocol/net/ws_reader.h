// The WebSocket reader assembles messages and returns interleaved control frames in order.
#pragma once

#include "protocol/net/ws.h"

namespace caliper_net {

class WsReader {
public:
    WsReader(bool server, const Options& options) : server_(server), opt_(options) {}

    // A zero opcode and no error mean that the next read continues this frame or message.
    struct Result {
        uint8_t op = 0;
        Bytes payload;
        uint16_t error = 0;
        std::string reason;
    };

    Result read(const uint8_t*& p, size_t& n, bool open);

private:
    Result parse_header(bool open);

    Result end_frame(bool open);

    bool server_;
    const Options& opt_;
    uint8_t hdr_[14] = {};
    size_t hdr_have_ = 0, hdr_need_ = 2;
    bool in_payload_ = false;
    uint64_t payload_left_ = 0;
    bool masked_ = false;
    uint8_t mask_[4] = {};
    size_t mask_pos_ = 0;
    uint8_t cur_op_ = 0;
    bool cur_fin_ = false;
    uint8_t msg_op_ = 0;   // opcode of the message being reassembled, 0 = none
    Bytes msg_;
    Bytes ctrl_;
};

}  // namespace caliper_net
