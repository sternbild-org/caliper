#pragma once
// A hub runs on its own thread. The test thread owns and pumps the peers.
// A peer records each message and close. Setup and encoding errors fail the test.
#include "caliper/live_net.h"
#include "protocol/net/hub.h"
#include "protocol/net/wire.h"
#include "protocol/net/ws.h"
#include "protocol/net/ws_client.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace hub_test {

namespace wire = caliper_net::wire;
using caliper_net::Bytes;
using caliper_net::Hub;
using caliper_net::HubOptions;
using caliper_net::Json;

inline const std::vector<std::string> kCaps31 = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_SELECTION};
inline const std::vector<std::string> kProducer31 = {CALIPER_NET_CAP_EVENTS, CALIPER_NET_CAP_CONTROLS,
                                              CALIPER_NET_CAP_SELECTION};

inline const std::string kToken = "hub_test_token-0123456789abcdef";

inline uint64_t mono_ns() {
    using namespace std::chrono;
    return (uint64_t)duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

// ---- the hub on a thread -------------------------------------------------------------------
struct HubRunner {
    std::unique_ptr<Hub> hub;
    std::thread thread;

    explicit HubRunner(HubOptions o = HubOptions()) {
        if (o.token.empty()) o.token = kToken;
        hub = std::make_unique<Hub>(std::move(o));
        std::string err;
        REQUIRE_MESSAGE(hub->listen(&err), err);
        thread = std::thread([this] { hub->run(); });
    }
    ~HubRunner() { stop(); }
    void stop() {
        if (thread.joinable()) {
            hub->stop();
            thread.join();
        }
    }
    uint16_t port() const { return hub->port(); }
    std::string url(const std::string& token = kToken) const {
        return "ws://127.0.0.1:" + std::to_string(port()) + "/v3/stream?token=" + token;
    }
    caliper_net::HubStats stats() const { return hub->stats(); }
};

// ---- a client peer -------------------------------------------------------------------------
struct Msg {
    std::shared_ptr<Bytes> buf;
    wire::Message m;
    uint16_t type = 0;
    uint64_t at_ns = 0;
};

class Peer {
public:
    explicit Peer(caliper_net::Options o = caliper_net::Options()) : client_(o) {}
    virtual ~Peer() = default;

    bool connect(const std::string& url, const std::string& origin = {},
                 const std::vector<std::pair<std::string, std::string>>& headers = {}) {
        std::string err;
        return client_.connect(url, &err, origin, headers);
    }
    void send(const wire::Message& m) {
        std::vector<uint8_t> b;
        std::string error;
        REQUIRE_MESSAGE(wire::encode(m, &b, &error), wire::type_name(wire::message_type(m)), ": ", error);
        client_.send(b.data(), b.size());
    }
    void hello_viewer(std::vector<std::string> caps = {}) {
        wire::Hello h;
        h.role = CALIPER_NET_ROLE_VIEWER;
        h.capabilities = std::move(caps);
        send(h);
    }
    // 3.1: CONTROL from this viewer.
    void control(uint32_t request_id, const std::string& op, const std::string& name = {}, Json value = Json()) {
        wire::Control c;
        c.request_id = request_id;
        c.op = op;
        if (!name.empty()) c.name = name;
        c.value = value;
        send(c);
    }
    std::vector<const wire::ControlReply*> control_replies(uint32_t request_id) const {
        std::vector<const wire::ControlReply*> v;
        for (auto* r : all<wire::ControlReply>())
            if (r->request_id == request_id) v.push_back(r);
        return v;
    }
    // The position of the first message of a type in the inbox, -1 when none.
    int first_index(uint16_t type) const {
        for (size_t i = 0; i < inbox.size(); ++i)
            if (inbox[i].type == type) return (int)i;
        return -1;
    }
    void poll(int ms = 0) {
        for (auto& e : client_.poll(ms)) {
            using T = caliper_net::Event::Type;
            if (e.type == T::Open) {
                open = true;
                on_open();
            } else if (e.type == T::Closed) {
                closed = true;
                close_code = e.code;
                close_reason = e.reason;
                http_status = e.http_status;
            } else if (e.type == T::Message) {
                Msg msg;
                msg.buf = std::make_shared<Bytes>(std::move(e.data));
                msg.at_ns = mono_ns();
                const wire::DecodeResult r = wire::decode(msg.buf->data(), msg.buf->size(), &msg.m);
                if (!r.ok()) continue;
                msg.type = r.type;
                if (answer_pings)
                    if (auto* pi = std::get_if<wire::Ping>(&msg.m)) send(wire::Pong{pi->nonce});
                inbox.push_back(msg);
                on(inbox.back());
            }
        }
    }
    void close(uint16_t code = 1000, const std::string& reason = {}) { client_.close(code, reason); }
    size_t queued() const { return client_.queued_bytes(); }

    template <typename T>
    std::vector<const T*> all() const {
        std::vector<const T*> v;
        for (const auto& x : inbox)
            if (auto* p = std::get_if<T>(&x.m)) v.push_back(p);
        return v;
    }
    template <typename T>
    const T* last() const {
        for (auto it = inbox.rbegin(); it != inbox.rend(); ++it)
            if (auto* p = std::get_if<T>(&it->m)) return p;
        return nullptr;
    }
    template <typename T>
    size_t count() const {
        return all<T>().size();
    }
    const wire::ViewReply* reply(uint32_t request_id) const {
        for (auto* r : all<wire::ViewReply>())
            if (r->request_id == request_id) return r;
        return nullptr;
    }
    std::vector<const wire::Snapshot*> snapshots(uint32_t sub) const {
        std::vector<const wire::Snapshot*> v;
        for (auto* s : all<wire::Snapshot>())
            if (s->sub == sub) v.push_back(s);
        return v;
    }
    // Values of the series received on `sub`, by absolute index.
    std::map<uint64_t, float> series(uint32_t sub) const {
        std::map<uint64_t, float> out;
        for (auto* s : all<wire::Series>()) {
            if (s->sub != sub) continue;
            const size_t n = s->values.size / 4;
            for (size_t i = 0; i < n; ++i) {
                float f;
                std::memcpy(&f, s->values.data + 4 * i, 4);
                out[s->start + i] = f;
            }
        }
        return out;
    }
    const wire::Sessions* sessions() const { return last<wire::Sessions>(); }
    const wire::Views* views() const { return last<wire::Views>(); }

    void subscribe(uint32_t sub, const std::string& view, uint32_t request_id, Json data_view = Json(),
                   double rate = 0) {
        wire::Subscribe s;
        s.sub = sub;
        s.view = view;
        s.request_id = request_id;
        s.data_view = data_view;
        if (rate > 0) s.max_rate = rate;
        send(s);
    }
    void attach(const std::string& session) {
        wire::Attach a;
        if (!session.empty()) a.session = session;
        send(a);
    }

    std::deque<Msg> inbox;
    std::string close_reason;
    bool answer_pings = true;   // as every real peer does
    bool open = false, closed = false;
    uint16_t close_code = 0;
    int http_status = 0;

protected:
    virtual void on_open() {}
    virtual void on(Msg&) {}
    caliper_net::Client client_;
};

// ---- the fake producer ---------------------------------------------------------------------
// Views: "heat" (a heatmap of a (rows 64, cols 64) source "w"), "loss" (a
// series). Resolution: a heatmap data view gets source "w" and its budget
// filled in; a data view with the key "bad" is refused; a series resolves to
// {"budget": {"max_backfill": n}}.
class FakeProducer : public Peer {
public:
    wire::Identity id;
    std::string chosen;                   // the id the hub chose (WELCOME)
    bool welcomed = false;
    struct Sub {
        std::string view;
        Json resolved;
        double rate = 60;
    };
    std::map<uint32_t, Sub> subs;
    std::vector<float> loss;              // values [loss_base, total())
    uint64_t loss_base = 0;
    std::vector<wire::Event> events;
    std::vector<std::string> byes;
    int subscribes = 0, unsubscribes = 0;
    uint64_t seq = 0;
    bool send_views_on_welcome = true;
    // 3.1
    std::vector<std::string> caps = {CALIPER_NET_CAP_EVENTS};
    std::optional<wire::Welcome> welcome;
    bool send_controls_on_welcome = false;         // CONTROLS right after VIEWS
    std::vector<wire::Control> controls_in;        // the CONTROLs the hub forwarded
    std::vector<uint32_t> queued_runs;             // request ids of runs answered `queued`

    FakeProducer(const std::string& sid, uint64_t pid, uint64_t start = 1763200000000ull) {
        id.id = sid;
        id.script = "fake_train.py";
        id.pid = pid;
        id.start_unix_ms = start;
    }

    void hello() {
        wire::Hello h;
        h.role = CALIPER_NET_ROLE_PRODUCER;
        h.capabilities = caps;
        h.session = id.to_json();
        send(h);
    }

    static Json views_json() {
        Json views = Json::array();
        Json heat = Json::object();
        heat.set("id", 1);
        heat.set("name", "heat");
        heat.set("kind", (int)CALIPER_NET_KIND_HEATMAP);
        Json src = Json::object();
        src.set("name", "w");
        src.set("dtype", "f32");
        Json dims = Json::array();
        for (const char* d : {"rows", "cols"}) {
            Json e = Json::object();
            e.set("name", d);
            e.set("size", 64);
            dims.push(e);
        }
        src.set("dims", dims);
        Json sources = Json::array();
        sources.push(src);
        heat.set("sources", sources);
        views.push(heat);
        Json loss = Json::object();
        loss.set("id", 2);
        loss.set("name", "loss");
        loss.set("kind", (int)CALIPER_NET_KIND_SERIES);
        loss.set("sources", Json::array());
        views.push(loss);
        return views;
    }

    // With `selection` announced (3.1), the rows of "heat" index the item space
    // "samples" and the series "loss" the space "step".
    void send_views() {
        wire::Views v;
        v.views = views_json();
        if (std::find(caps.begin(), caps.end(), CALIPER_NET_CAP_SELECTION) != caps.end()) {
            Json with = Json::array();
            for (const Json& e : v.views.items()) {
                Json x = e;
                if (x.find("name")->as_string() == "loss") {
                    x.set("items", "step");
                } else {
                    Json src = x.find("sources")->at(0);
                    Json dims = Json::array();
                    for (size_t i = 0; i < src.find("dims")->size(); ++i) {
                        Json d = src.find("dims")->at(i);
                        if (i == 0) d.set("items", "samples");
                        dims.push(d);
                    }
                    src.set("dims", dims);
                    Json srcs = Json::array();
                    srcs.push(src);
                    x.set("sources", srcs);
                }
                with.push(x);
            }
            v.views = with;
        }
        send(v);
    }

    std::vector<uint32_t> subs_of(const std::string& view) const {
        std::vector<uint32_t> v;
        for (auto& kv : subs)
            if (kv.second.view == view) v.push_back(kv.first);
        return v;
    }

    // One snapshot of "heat" (H x W, every value `fill`) for each open subscription.
    int snapshot(float fill, int H = 4, int W = 8) {
        std::vector<float> data((size_t)H * W, fill);
        int n = 0;
        ++seq;
        for (uint32_t sub : subs_of("heat")) {
            wire::Snapshot s;
            s.sub = sub;
            s.view = "heat";
            s.seq = seq;
            s.stamp_ns = mono_ns();
            s.kind = CALIPER_NET_KIND_HEATMAP;
            s.data_view = subs[sub].resolved;
            s.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {H, W}, data.data(), data.size() * 4);
            s.flags = CALIPER_NET_SNAP_AUTO_VMIN | CALIPER_NET_SNAP_AUTO_VMAX;
            s.stats = {fill, fill};
            if (std::find(caps.begin(), caps.end(), CALIPER_NET_CAP_SELECTION) != caps.end()) {
                // 3.1 viewers map a selection onto the source: the 64 x 64
                // source pooled into the H x W payload.
                s.axes = Json::array();
                for (auto [dim, n] : {std::pair<const char*, int>{"rows", H}, {"cols", W}}) {
                    Json a = Json::object();
                    a.set("dim", dim);
                    a.set("start", 0);
                    a.set("step", 1);
                    a.set("count", 64);
                    a.set("size", n);
                    s.axes.push(a);
                }
            }
            send(s);
            ++n;
        }
        return n;
    }

    uint64_t total() const { return loss_base + loss.size(); }

    void append(const std::vector<float>& v) {
        const uint64_t start = total();
        loss.insert(loss.end(), v.begin(), v.end());
        for (uint32_t sub : subs_of("loss")) send_series(sub, start, total());
    }

    // Keeps only the newest `keep` values (absolute indices go on).
    void forget(size_t keep) {
        if (loss.size() <= keep) return;
        const size_t drop = loss.size() - keep;
        loss.erase(loss.begin(), loss.begin() + (std::ptrdiff_t)drop);
        loss_base += drop;
    }

    void send_series(uint32_t sub, uint64_t a, uint64_t b) {
        while (a < b) {
            const uint64_t e = std::min<uint64_t>(b, a + CALIPER_NET_SERIES_MAX_VALUES);
            wire::Series s;
            s.sub = sub;
            s.view = "loss";
            s.start = a;
            s.total = total();
            s.stamp_ns = mono_ns();
            s.values = wire::Section::make("values", CALIPER_NET_DTYPE_F32, {(int64_t)(e - a)},
                                           loss.data() + (a - loss_base), (e - a) * 4);
            send(s);
            a = e;
        }
    }

protected:
    void on_open() override { hello(); }

    void on(Msg& msg) override {
        if (auto* w = std::get_if<wire::Welcome>(&msg.m)) {
            welcomed = true;
            welcome = *w;
            wire::Identity got;
            if (wire::Identity::parse(w->session, &got)) chosen = got.id;
            if (send_views_on_welcome) send_views();
            if (send_controls_on_welcome) send_controls("running", 0.001);
        } else if (auto* c = std::get_if<wire::Control>(&msg.m)) {
            // As a script would: pause/resume/step at once, set with the
            // clamped value, run queued and finished later (finish_run).
            controls_in.push_back(*c);
            wire::ControlReply r;
            r.request_id = c->request_id;
            r.op = c->op;
            r.name = c->name;
            if (c->op == CALIPER_NET_OP_RUN) {
                r.status = CALIPER_NET_STATUS_QUEUED;
                queued_runs.push_back(c->request_id);
            } else {
                r.status = CALIPER_NET_STATUS_OK;
                if (c->op == CALIPER_NET_OP_INTERPRET) { r.result = Json::object(); r.result.set("state", "idle"); }
                if (c->op == CALIPER_NET_OP_SET) r.value = Json(std::min(0.1, c->value.as_double()));
            }
            send(r);
        } else if (auto* s = std::get_if<wire::Subscribe>(&msg.m)) {
            ++subscribes;
            subs.erase(s->sub);
            wire::ViewReply r;
            r.request_id = s->request_id;
            r.sub = s->sub;
            r.view = s->view;
            const Json dv = s->data_view.is_object() ? s->data_view : Json::object();
            if (s->view != "heat" && s->view != "loss") {
                Json e = Json::object();
                e.set("code", CALIPER_NET_ERR_UNKNOWN_VIEW);
                e.set("message", "no view");
                r.error = e;
                send(r);
                return;
            }
            if (dv.has("bad")) {
                Json e = Json::object();
                e.set("code", CALIPER_NET_ERR_BAD_DATA_VIEW);
                e.set("message", "bad");
                r.error = e;
                send(r);
                return;
            }
            Json res = Json::object();
            uint64_t back = total() + (1u << 20);
            if (s->view == "heat") {
                res.set("source", "w");
                for (auto& m : dv.members())
                    if (m.first != "budget") res.set(m.first, m.second);
                Json budget = Json::object();
                uint64_t ext = 512;
                if (const Json* b = dv.find("budget"))
                    if (const Json* x = b->find("max_extent")) x->get_u64(&ext);
                budget.set("max_extent", ext);
                budget.set("pool", "mean");
                res.set("budget", budget);
            } else {
                if (const Json* b = dv.find("budget"))
                    if (const Json* x = b->find("max_backfill")) x->get_u64(&back);
                Json budget = Json::object();
                budget.set("max_backfill", back);
                res.set("budget", budget);
            }
            r.data_view = res;
            subs[s->sub] = Sub{s->view, res, s->max_rate ? *s->max_rate : 60.0};
            send(r);
            if (s->view == "loss") {
                const uint64_t from = std::max(loss_base, total() > back ? total() - back : 0);
                if (from < total()) send_series(s->sub, from, total());
            }
        } else if (auto* u = std::get_if<wire::Unsubscribe>(&msg.m)) {
            ++unsubscribes;
            subs.erase(u->sub);
        } else if (auto* e = std::get_if<wire::Event>(&msg.m)) {
            events.push_back(*e);
        } else if (auto* b = std::get_if<wire::Bye>(&msg.m)) {
            byes.push_back(b->reason);
        }
    }

public:
    // The run state, "lr" and an optional text parameter for the App.
    void send_controls(const char* state, double lr, int64_t step = -1, const std::string& prompt = {}) {
        wire::Controls c;
        c.run.set("state", state);
        if (step >= 0) c.run.set("step", step);
        Json param = Json::object();
        param.set("name", "lr");
        param.set("type", CALIPER_NET_PARAM_NUMBER);
        param.set("value", lr);
        param.set("min", 1e-05);
        param.set("max", 0.1);
        c.params.push(param);
        if (!prompt.empty())
            c.params.push(Json::object_of({{"name", "prompt"}, {"type", CALIPER_NET_PARAM_TEXT},
                                           {"value", prompt}, {"pending", "next prompt"}}));
        Json action = Json::object();
        action.set("name", "save");
        action.set("running", false);
        action.set("queued", !queued_runs.empty());
        c.actions.push(action);
        send(c);
    }
    void send_selection(const std::string& space, std::vector<uint64_t> items, const std::string& view = {}) {
        wire::Selection sel;
        sel.space = space;
        for (uint64_t i : items) sel.items.push(i);
        if (!view.empty()) sel.view = view;
        send(sel);
    }
    void finish_run(uint32_t request_id, const std::string& message) {
        wire::ControlReply r;
        r.request_id = request_id;
        r.op = CALIPER_NET_OP_RUN;
        r.status = CALIPER_NET_STATUS_OK;
        r.name = std::string("save");
        r.message = message;
        send(r);
    }
};

// ---- pumping every client -------------------------------------------------------------------
struct World {
    std::vector<Peer*> peers;
    void add(Peer* p) { peers.push_back(p); }
    void once() {
        for (Peer* p : peers) p->poll(0);
    }
    bool until(const std::function<bool()>& done) {
        for (;;) {
            once();
            if (done()) return true;
            std::this_thread::yield();
        }
    }
};

// A barrier for the checks that something did not arrive: the peer pings the
// hub and waits for the PONG, which the hub sends after it has handled every
// message the peer sent before, behind everything it had queued for the peer.
inline void sync(World& w, Peer& peer) {
    static uint32_t nonce = 9000;
    const uint32_t n = ++nonce;
    peer.send(wire::Ping{n});
    REQUIRE(w.until([&] {
        if (peer.closed) return true;
        for (auto* x : peer.all<wire::Pong>())
            if (x->nonce == n) return true;
        return false;
    }));
    REQUIRE_FALSE(peer.closed);
}

// A viewer connected and welcomed (3.1: with these capabilities).
inline std::unique_ptr<Peer> viewer(World& w, const HubRunner& h, std::vector<std::string> caps = {},
                                    caliper_net::Options options = {}) {
    auto v = std::make_unique<Peer>(options);
    REQUIRE(v->connect(h.url()));
    w.add(v.get());
    REQUIRE(w.until([&] { return v->open; }));
    v->hello_viewer(std::move(caps));
    REQUIRE(w.until([&] { return v->count<wire::Welcome>() == 1 && v->sessions(); }));
    return v;
}

inline std::unique_ptr<FakeProducer> producer(World& w, const HubRunner& h, const std::string& id, uint64_t pid,
                                       uint64_t start = 1763200000000ull, std::vector<std::string> caps = {},
                                       bool controls_on_welcome = false) {
    auto p = std::make_unique<FakeProducer>(id, pid, start);
    if (!caps.empty()) p->caps = std::move(caps);
    p->send_controls_on_welcome = controls_on_welcome;
    REQUIRE(p->connect(h.url()));
    w.add(p.get());
    REQUIRE(w.until([&] { return p->welcomed; }));
    return p;
}

}  // namespace hub_test
