// Publish each network view and its sequence to the frame thread.
// The source owns subscriptions and locks each handoff. A missing view gives a null result.
#pragma once

#include "compute/live/live_source.h"
#include "protocol/net/wire.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace caliper_live {

struct NetView;

// The receiver fixes the identity at creation. The source lock guards the
// offer, reply and sequence. Only the receiver writes the offer.
class NetPublishedView {
public:
    NetPublishedView(uint64_t key, const caliper_net::wire::ViewInfo& info);
    const caliper_net::Json& offer() const { return offer_; }
    void set_offer(const caliper_net::Json& offer) { offer_ = offer; }
    void resolve(const caliper_net::Json& reply) { resolved_ = reply; }
    void data_view(caliper_net::Json* resolved, caliper_net::Json* offer) const;
    uint64_t sequence() const { return seq_; }
    uint64_t advance();

    const uint64_t key;
    const std::string name;
    const uint32_t kind;
    const uint64_t view_id;

private:
    caliper_net::Json offer_, resolved_;
    uint64_t seq_ = 0;
};

// The source lock guards the published list, generation, probe rows and cadences.
class NetPublication {
public:
    // Both threads retain a view until the frame releases its last buffers.
    using Views = std::vector<std::shared_ptr<NetView>>;
    using Ids = std::map<std::string, uint64_t>;
    using Cadences = std::map<std::string, std::string>;

    struct Probes {
        std::optional<std::size_t> rows;
        Ids series_ids;
        Ids ids;
    };

    // Only the network thread changes the session and assigns view keys.
    class Receiver {
    public:
        void note_timelines(const caliper_net::wire::Views& v);
        bool timelines_listed() const { return timelines_listed_; }
        bool same_session(const std::string& session) const { return views_session_ == session; }
        bool session_changed(const std::string& session) const;
        void set_session(const std::string& session) { views_session_ = session; }
        Probes probes(const caliper_net::wire::Views& v) const;
        bool probes_changed(const Probes& probes) const;
        bool is_probe(const std::string& name) const;
        void set_probes(Ids ids);
        std::shared_ptr<NetView> create(const caliper_net::wire::ViewInfo& info);

    private:
        bool timelines_listed_ = false;
        std::string views_session_;   // kept across reconnects
        Ids probe_offer_ids_;
        uint64_t next_key_ = 1;
    };

    // Only the frame thread reads its copy. A loan ends at the next sync.
    class Frame {
    public:
        NetView* find(uint64_t key) const;
        NetView* find(const std::string& name) const;

    private:
        friend class NetPublication;
        uint64_t seen_gen_ = UINT64_MAX;
        Views frame_views_;
    };

    static std::shared_ptr<NetView> match(const Views& old, const caliper_net::wire::ViewInfo& vi);
    static void set_offers(const Views& next, const caliper_net::wire::Views& v);
    void publish(const Views& next, std::optional<std::size_t> probe_rows, Receiver& receiver,
                 const std::string& session);
    Views snapshot() const { return views_; }
    std::shared_ptr<NetView> find(uint64_t key) const;
    bool sync(Frame& frame, std::vector<SourceView>* views) const;
    void set_cadence(const std::string& name, const caliper_net::Json& cadence);
    void clear_cadences();
    Cadences cadences() const { return cadences_; }

private:
    Views views_;
    uint64_t views_gen_ = 0;
    std::optional<std::size_t> probe_offer_rows_;
    Cadences cadences_;
};

}  // namespace caliper_live
