// WebSocket output holds queued frames and accounts for each write or discard.
#include "protocol/net/ws_output.h"

#include "protocol/net/ws_frame.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <random>

namespace caliper_net {
namespace {

std::mt19937_64& rng() {
    static thread_local std::mt19937_64 g{[] {
        std::random_device rd;
        return ((uint64_t)rd() << 32) ^ rd();
    }()};
    return g;
}

// Check the whole message before the first frame enters the queue. Subtract
// each part from the limit before adding the prefix and body sizes.
bool message_fits(const Options& opt, bool client, size_t queued, size_t len, size_t prefix = 0) {
    if (queued > opt.max_queued_bytes) return false;
    const size_t available = opt.max_queued_bytes - queued;
    if (prefix > available || len > available - prefix) return false;
    const size_t n = prefix + len;
    const size_t room = available - n;
    // Keep the reserve for one maximum RFC 6455 section 5.2 header
    // (two base bytes, eight length bytes and four mask bytes).
    if (room < 14) return false;
    const size_t frag = opt.send_fragment_bytes;
    if (!frag || n <= frag) return true;

    // Each fragment has its own length field and each client frame has a mask.
    const auto header_bytes = [client](size_t size) -> size_t {
        return 2 + (size < 126 ? 0 : size <= 0xffff ? 2 : 8) + (client ? 4 : 0);
    };
    // Only the last fragment can be short. Divide the space left for the
    // other headers to avoid overflow in the total header size.
    const size_t preceding = (n - 1) / frag;
    const size_t last = n - preceding * frag;
    return preceding <= (room - header_bytes(last)) / header_bytes(frag);
}

}  // namespace

bool WsOutput::send_message(SharedBytes msg, bool binary, const std::shared_ptr<SendReceipt>& receipt) {
    if (!msg || !message_fits(opt_, client_, out_bytes_, msg->size())) return false;
    const size_t n = msg->size();
    const uint8_t op = binary ? 2 : 1;
    const size_t frag = opt_.send_fragment_bytes ? opt_.send_fragment_bytes : n;
    size_t off = 0;
    bool first = true;
    do {
        const size_t len = std::min(frag, n - off);
        const bool fin = off + len == n;
        queue_frame(first ? op : 0, fin, msg, off, len, /*data=*/true, /*priority=*/false);
        off += len;
        first = false;
    } while (off < n);
    out_.back().receipt = receipt;
    ++out_msgs_;
    return true;
}

bool WsOutput::send_prefixed(Bytes prefix, SharedBytes body, size_t off, size_t len) {
    if (!body || off > body->size() || len > body->size() - off) return false;
    if (!message_fits(opt_, client_, out_bytes_, len, prefix.size())) return false;
    if (client_ || opt_.send_fragment_bytes) {
        auto whole = std::make_shared<Bytes>(std::move(prefix));
        whole->insert(whole->end(), body->begin() + (std::ptrdiff_t)off,
                      body->begin() + (std::ptrdiff_t)(off + len));
        return send_message(std::move(whole), true);
    }
    Out o;
    ws_frame::append_header(o.head, 0x2, true, false, prefix.size() + len);
    o.head.insert(o.head.end(), prefix.begin(), prefix.end());
    o.body = std::move(body);
    o.begin = off;
    o.end = off + len;
    o.data = true;
    o.ends_message = true;
    out_bytes_ += o.head.size() + len;
    out_.push_back(std::move(o));
    ++out_msgs_;
    return true;
}

bool WsOutput::send_control(uint8_t op, const std::string& payload, bool priority) {
    auto b = std::make_shared<Bytes>(payload.begin(), payload.end());
    queue_frame(op, true, b, 0, b->size(), false, priority);
    return true;
}

void WsOutput::queue_goodbye(const SharedBytes& bye) {
    queue_frame(2, true, bye, 0, bye->size(), true, false);
    out_.back().goodbye = true;
    ++out_msgs_;
}

void WsOutput::queue_raw(const std::string& s, bool upgrade) {
    Out o;
    o.upgrade = upgrade;
    o.head.assign(s.begin(), s.end());
    out_bytes_ += o.head.size();
    out_.push_back(std::move(o));
}

void WsOutput::drop_unsent_pong() {
    for (auto it = out_.begin(); it != out_.end(); ++it) {
        if (it->sent > 0) continue;
        if (it->data) return;
        if (it->body && !it->head.empty() && it->head[0] == (0x80 | 0xA)) {   // a frame, not raw HTTP
            out_bytes_ -= it->head.size() + (it->end - it->begin);
            out_.erase(it);
            return;
        }
    }
}

void WsOutput::drop_unsent_data() {
    for (auto it = out_.begin(); it != out_.end();) {
        if (it->data && it->sent == 0) {
            discarded_ += it->head.size() + (it->end - it->begin);
            out_bytes_ -= it->head.size() + (it->end - it->begin);
            if (it->ends_message) --out_msgs_;
            it = out_.erase(it);
        } else {
            ++it;
        }
    }
}

bool WsOutput::prepare_abort() {
    if (fragment_open_ || (!out_.empty() && out_.front().sent)) return false;
    // A pending HTTP upgrade must precede all WebSocket frames.
    auto it = out_.begin();
    while (it != out_.end() && !it->goodbye && !it->close_frame) {
        if (it->upgrade) {
            ++it;
            continue;
        }
        const size_t bytes = it->head.size() + it->end - it->begin;
        discarded_ += bytes;
        out_bytes_ -= bytes;
        if (it->ends_message) --out_msgs_;
        it = out_.erase(it);
    }
    return true;
}

std::pair<const uint8_t*, size_t> WsOutput::next_bytes() const {
    const Out& o = out_.front();
    if (o.sent < o.head.size()) return {o.head.data() + o.sent, o.head.size() - o.sent};
    const size_t b = o.begin + (o.sent - o.head.size());
    if (b == o.end) return {nullptr, 0};
    return {o.body->data() + b, o.end - b};
}

void WsOutput::consume(size_t n) {
    out_.front().sent += n;
    out_bytes_ -= n;
}

bool WsOutput::finish_frame() {
    const Out& o = out_.front();
    if (o.receipt) o.receipt->sent_at = std::chrono::steady_clock::now();
    if (o.data) fragment_open_ = !o.ends_message;
    if (o.ends_message) --out_msgs_;
    return o.close_frame;
}

void WsOutput::queue_frame(uint8_t op, bool fin, const SharedBytes& body, size_t off, size_t len, bool data,
                 bool priority) {
    Out o;
    ws_frame::append_header(o.head, op, fin, client_, len);
    if (client_) {
        uint8_t key[4];
        const uint64_t r = rng()();
        std::memcpy(key, &r, 4);
        o.head.insert(o.head.end(), key, key + 4);
        auto masked = std::make_shared<Bytes>(body->begin() + (std::ptrdiff_t)off,
                                              body->begin() + (std::ptrdiff_t)(off + len));
        ws_frame::apply_mask(masked->data(), masked->size(), key, 0);
        o.body = std::move(masked);
        o.begin = 0;
        o.end = len;
    } else {
        o.body = body;
        o.begin = off;
        o.end = off + len;
    }
    o.data = data;
    o.ends_message = data && fin;
    o.close_frame = op == 0x8;
    out_bytes_ += o.head.size() + len;
    if (priority) {
        // After a partly written frame (frames never interleave), before the rest.
        auto at = out_.begin();
        if (at != out_.end() && at->sent > 0) ++at;
        out_.insert(at, std::move(o));
    } else {
        out_.push_back(std::move(o));
    }
}

}  // namespace caliper_net
