// The WebSocket reader assembles messages and returns interleaved control frames in order.
#include "protocol/net/ws_reader.h"

#include "protocol/net/ws_frame.h"

#include <algorithm>
#include <cstring>

namespace caliper_net {

WsReader::Result WsReader::read(const uint8_t*& p, size_t& n, bool open) {
    if (!in_payload_) {
        const size_t want = hdr_need_ - hdr_have_;
        const size_t take = std::min(want, n);
        std::memcpy(hdr_ + hdr_have_, p, take);
        hdr_have_ += take;
        p += take;
        n -= take;
        if (hdr_have_ < hdr_need_) return {};
        return parse_header(open);
    }
    const size_t take = (size_t)std::min<uint64_t>(payload_left_, n);
    Bytes& dst = cur_op_ >= 0x8 ? ctrl_ : msg_;
    const size_t at = dst.size();
    dst.insert(dst.end(), p, p + take);
    if (masked_) ws_frame::apply_mask(dst.data() + at, take, mask_, mask_pos_);
    mask_pos_ += take;
    payload_left_ -= take;
    p += take;
    n -= take;
    if (payload_left_ == 0) return end_frame(open);
    return {};
}

WsReader::Result WsReader::parse_header(bool open) {
    const size_t need = ws_frame::header_size(hdr_);
    if (hdr_need_ < need) {
        hdr_need_ = need;
        return {};
    }
    const auto header = ws_frame::decode_header(hdr_);
    const auto [fin, op, masked, len, pos] = header;
    hdr_have_ = 0;
    hdr_need_ = 2;
    if (const auto error = ws_frame::header_error(hdr_, header, server_); !error.empty()) {
        return {0, {}, kCloseProtocolError, error};
    }
    const bool control = op >= 0x8;
    if (!control && op == 0) {
        if (msg_op_ == 0) { return {0, {}, kCloseProtocolError, "a continuation without a message"}; }
    } else if (!control) {
        if (msg_op_ != 0) { return {0, {}, kCloseProtocolError, "a new message inside a fragmented one"}; }
    }
    if (!control) {
        if (len > opt_.max_message_bytes || msg_.size() + len > opt_.max_message_bytes) {
            return {0, {}, kCloseTooBig, "message larger than " + std::to_string(opt_.max_message_bytes) + " bytes"};
        }
        if (op != 0) {
            msg_op_ = op;
            msg_.clear();
            if (fin) msg_.reserve((size_t)len);
        }
    } else {
        ctrl_.clear();
    }
    masked_ = masked;
    if (masked) std::memcpy(mask_, hdr_ + pos, 4);
    mask_pos_ = 0;
    cur_op_ = op;
    cur_fin_ = fin;
    payload_left_ = len;
    in_payload_ = true;
    if (len == 0) return end_frame(open);
    return {};
}

WsReader::Result WsReader::end_frame(bool open) {
    in_payload_ = false;
    Result result;
    if (cur_op_ >= 0x8) {
        result.op = cur_op_;
        result.payload.swap(ctrl_);
        return result;
    }
    if (!cur_fin_) return {};
    const uint8_t mop = msg_op_;
    msg_op_ = 0;
    if (!open) {
        msg_.clear();
        return {};
    }
    result.op = mop;
    result.payload.swap(msg_);
    return result;
}

}  // namespace caliper_net
