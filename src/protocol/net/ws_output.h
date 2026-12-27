// WebSocket output holds queued frames and accounts for each write or discard.
#pragma once

#include "protocol/net/ws.h"

#include <deque>

namespace caliper_net {

class WsOutput {
public:
    WsOutput(bool client, const Options& options) : client_(client), opt_(options) {}

    bool empty() const { return out_.empty(); }
    size_t unsent_bytes() const { return discarded_ + out_bytes_; }
    size_t queued_bytes() const { return out_bytes_; }
    size_t queued_messages() const { return out_msgs_; }

    bool send_message(SharedBytes msg, bool binary, const std::shared_ptr<SendReceipt>& receipt = {});

    // One binary message: `prefix`, then body[off, off + len). On the server
    // side (unmasked, unfragmented) the prefix rides in the frame head and the
    // body is shared; otherwise the message is joined first.
    bool send_prefixed(Bytes prefix, SharedBytes body, size_t off, size_t len);

    bool send_control(uint8_t op, const std::string& payload, bool priority);

    void queue_goodbye(const SharedBytes& bye);

    void queue_raw(const std::string& s, bool upgrade = false);

    // The pong still waiting in the queue, if any: control frames queue ahead
    // of unsent data, behind at most one partly written frame.
    void drop_unsent_pong();

    // A failing close: unsent data frames go (nothing may follow a close).
    void drop_unsent_data();

    // RFC 6455 section 7.1.7 permits a disconnect. A BYE cannot replace
    // the tail of a frame or follow an unfinished fragmented message.
    bool prepare_abort();

    std::pair<const uint8_t*, size_t> next_bytes() const;

    void consume(size_t n);

    bool finish_frame();

    void pop_frame() { out_.pop_front(); }

private:
    struct Out {
        Bytes head;            // the frame header (or raw bytes when body is null)
        SharedBytes body;      // shared payload (server) or a masked copy (client)
        size_t begin = 0, end = 0;
        size_t sent = 0;       // over head + [begin, end)
        bool data = false;     // a data frame (dropped by a failing close)
        bool ends_message = false;
        bool close_frame = false;
        bool goodbye = false;
        bool upgrade = false;
        std::shared_ptr<SendReceipt> receipt;
    };

    void queue_frame(uint8_t op, bool fin, const SharedBytes& body, size_t off, size_t len, bool data,
                     bool priority);

    bool client_;
    const Options& opt_;
    std::deque<Out> out_;
    size_t out_bytes_ = 0;
    size_t out_msgs_ = 0;
    bool fragment_open_ = false;
    size_t discarded_ = 0;
};

}  // namespace caliper_net
