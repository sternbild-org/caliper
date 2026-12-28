#pragma once
// A fake producer of wire protocol v3 for the tests of the native viewer: the WebSocket server of
// protocol/net/ws_server.h and the encoder of protocol/net/wire.h, which behave as caliper.serve() does.
#include "protocol/base/load_log.h"
#include "protocol/net/wire.h"
#include "protocol/net/ws_client.h"
#include "protocol/net/ws_server.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace live_net_test {

namespace wire = caliper_net::wire;
using caliper_net::Json;

// ---- the fake producer -------------------------------------------------------------------
// One thread owns the server; the test hands it work through call(), which
// runs a function on that thread and returns its result.
class FakeProducer {
public:
    std::string token = "fake_token-0123456789abcdef";
    wire::Identity id{"clp-test-4242", "fake_train.py", 4242, 1763200000000ull};
    Json views = Json::array();
    Json timelines;                     // 3.2: VIEWS "timelines" when not null
    uint16_t minor = CALIPER_NET_PROTOCOL_MINOR;   // the minor of the frames it sends
    bool empty_hub = false;              // WELCOME and SESSIONS with no producer
    std::shared_ptr<std::promise<void>> hello_answered;
    bool auto_attach = true;            // as caliper.serve(): attach a viewer to its one session
    bool exited = false;                // the script ended: a viewer that connects again finds the session ended
    std::string close_on_hello;         // a refusal before WELCOME
    bool drop_on_hello = false;
    bool malformed_upgrade = false;
    bool answer_pings = true;
    std::function<bool()> allow_welcome;

    // Producer-thread state (read through call()).
    caliper_net::ConnId conn = 0;
    int hellos = 0;
    std::vector<std::string> hello_caps;      // the capabilities of the last HELLO
    std::map<std::string, uint32_t> sub_of;   // view -> its open subscription
    std::map<std::string, int> subscribes;    // view -> SUBSCRIBEs received for it
    std::vector<uint32_t> unsubscribed;       // the subs of the UNSUBSCRIBEs received
    std::vector<float> series;                // the retained values of "loss"
    std::vector<int64_t> series_steps;        // and the steps of those that append() got with one
    std::vector<std::string> errors;          // ERROR codes the viewer sent
    std::vector<uint16_t> closes;             // close codes of ended connections
    std::vector<std::string> byes;            // BYE reasons the viewer sent
    std::vector<uint32_t> pongs;              // nonces of the viewer's PONGs
    uint64_t seq = 0;

    // ---- 3.1 ------------------------------------------------------------------
    std::vector<std::string> welcome_caps;    // WELCOME's capabilities
    std::optional<bool> welcome_control;      // WELCOME's control
    // As a script that calls a checkpoint and registered "lr" and "save": its
    // views name item spaces ("samples": the rows of "heat" and the points of
    // "pts"; "step": the series "loss"), CONTROLS follows VIEWS, a CONTROL is
    // answered and applied at once, and a select event with a space becomes
    // that space's SELECTION, with details.
    bool script31 = false;
    bool defer_controls = false;
    std::string refuse_subscription;
    std::shared_ptr<std::promise<void>> control_received;
    std::string run_state = CALIPER_NET_RUN_RUNNING;
    std::int64_t run_step = 7;
    double lr = 0.001;
    int saves = 0;
    std::vector<wire::Control> controls_in;   // every CONTROL received
    std::vector<wire::Event> events;          // every EVENT received
    std::vector<wire::ViewRequest> view_requests;   // every VIEW_REQUEST received

    FakeProducer() {
        std::string err;
        REQUIRE(server_->listen(0, &err));
        port_ = server_->port();
        add_view(1, "heat", CALIPER_NET_KIND_HEATMAP, {{"rows", 4}, {"cols", 8}});
        add_view(2, "img", CALIPER_NET_KIND_IMAGE, {{"h", 4}, {"w", 4}});
        add_view(3, "pts", CALIPER_NET_KIND_POINTS, {{"point", 6}});
        add_view(4, "loss", CALIPER_NET_KIND_SERIES, {});
        add_view(5, "hist", CALIPER_NET_KIND_HISTOGRAM, {{"x", 100}});
    }
    // The timelines of protocol 3.2: the step first, then the time.
    void list_timelines() {
        timelines = Json::array();
        for (auto [name, kind] : {std::pair<const char*, const char*>{"step", CALIPER_NET_TIMELINE_SEQUENCE},
                                  {"time", CALIPER_NET_TIMELINE_TIME}}) {
            Json t = Json::object();
            t.set("name", name);
            t.set("kind", kind);
            timelines.push(t);
        }
        minor = CALIPER_NET_MINOR_3_2;
    }
    void start() { thread_ = std::thread([this] { loop(); }); }
    ~FakeProducer() { stop(); }
    void stop() {
        stop_ = true;
        if (!drop_on_hello) server_->wake();
        if (thread_.joinable()) thread_.join();
    }

    // A crash sends no close frame. The next listener can count the reconnect.
    void restart_after_crash() {
        stop();
        server_ = std::make_unique<caliper_net::Server>();
        conn = 0;
        std::string err;
        REQUIRE(server_->listen(port_, &err));
        stop_ = false;
        start();
    }

    int attempts() const { return attempts_; }
    uint16_t port() const { return port_; }
    std::string url() const {
        return "ws://127.0.0.1:" + std::to_string(port()) + "/v3/stream?token=" + token;
    }

    template <typename F>
    auto call(F f) -> decltype(f(*this)) {
        using R = decltype(f(*this));
        auto task = std::make_shared<std::packaged_task<R()>>([this, f]() mutable { return f(*this); });
        std::future<R> fut = task->get_future();
        {
            std::lock_guard<std::mutex> g(mu_);
            tasks_.push_back([task] { (*task)(); });
        }
        server_->wake();
        return fut.get();
    }

    // Wait for a protocol event, independent of display and device speed.
    bool fence(int attempt) {
        auto done = std::make_shared<std::promise<bool>>();
        auto result = done->get_future();
        call([&](FakeProducer& f) {
            const uint32_t nonce = ++f.fence_nonce_;
            if (f.attempts_ == attempt && f.conn == f.attempt_conn_ && f.send(wire::Ping{nonce})) {
                f.fence_conn_ = f.conn;
                f.pong_received_ = done;
            } else {
                done->set_value(false);
            }
        });
        return result.get();
    }

    std::future<std::optional<uint32_t>> next_ping(int attempt) {
        auto done = std::make_shared<std::promise<std::optional<uint32_t>>>();
        auto result = done->get_future();
        call([&](FakeProducer& f) {
            f.ping_received_ = done;
            f.ping_attempt_ = attempt;
        });
        return result;
    }

    // ---- producer-thread actions (inside call()) ----------------------------------------
    void replace_views(Json next) {
        views = std::move(next);
        send_views();
    }

    bool send(const wire::Message& m) {
        std::vector<uint8_t> b;
        REQUIRE(wire::encode(m, &b, nullptr, minor));
        return conn && server_->send(conn, b.data(), b.size());
    }
    void send_raw(const std::vector<uint8_t>& b, bool binary = true) {
        if (conn) server_->send(conn, b.data(), b.size(), binary);
    }
    void close(uint16_t code) {
        if (conn) server_->close(conn, code, "test");
    }

    wire::Snapshot snap(const std::string& view, int64_t kind) {
        wire::Snapshot s;
        s.sub = sub_of.at(view);
        s.view = view;
        s.seq = ++seq;
        s.stamp_ns = stamp_now();
        s.kind = kind;
        return s;
    }

    void heatmap(const std::vector<float>& v, int H, int W, int cm, double vmin, double vmax, uint64_t flags,
                 std::vector<double> stats = {}) {
        wire::Snapshot s = snap("heat", CALIPER_NET_KIND_HEATMAP);
        // The payload axes: every row and column of the source, unpooled.
        s.axes = Json::array();
        for (auto [dim, n] : {std::pair<const char*, int>{"rows", H}, {"cols", W}}) {
            Json a = Json::object();
            a.set("dim", dim);
            a.set("start", 0);
            a.set("step", 1);
            a.set("count", n);
            a.set("size", n);
            s.axes.push(a);
        }
        s.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {H, W}, v.data(), v.size() * 4);
        s.colormap = cm;
        s.vmin = vmin;
        s.vmax = vmax;
        s.flags = flags;
        s.stats = std::move(stats);
        send(s);
    }

    // "world" (add_scene): a scene of the protocol 3.2 draft, 3-D with +z up.
    void add_scene(const std::string& name = "world") {
        Json v = Json::object();
        v.set("id", 7);
        v.set("name", name);
        v.set("kind", CALIPER_NET_KIND_SCENE);
        v.set("sources", Json::array());
        Json sc = Json::object();
        sc.set("space", CALIPER_NET_SPACE_3D);
        sc.set("up", "+z");
        sc.set("units", "m");
        v.set("scene", sc);
        views.push(v);
    }
    wire::SceneUpdate scene_update(const std::string& path, const char* part, const std::vector<float>& pos,
                                   bool is_static) {
        wire::SceneUpdate u;
        u.sub = sub_of.at("world");
        u.view = "world";
        u.seq = ++seq;
        u.stamp_ns = stamp_now();
        u.path = path;
        u.part = part;
        u.is_static = is_static;
        if (std::string(part) == CALIPER_NET_PART_LINES) u.params.set("mode", CALIPER_NET_LINES_SEGMENTS);
        u.arrays.push_back(wire::Section::make("positions", CALIPER_NET_DTYPE_F32, {(int64_t)pos.size() / 3, 3},
                                               pos.data(), pos.size() * 4));
        return u;
    }

    // "attn" (add_attention): attention maps of 4 heads, 8 queries by 6 keys.
    void add_attention() {
        add_view(6, "attn", CALIPER_NET_KIND_HEATMAP, {{"head", 4}, {"query", 8}, {"key", 6}});
    }
    static Json attn_default() {
        Json dv = Json::object(), index = Json::object();
        dv.set("source", "src");
        index.set("head", 0);
        dv.set("index", index);
        dv.set("reduce", Json::object());
        return dv;
    }
    // One snapshot of "attn" for the data view `dv`: one head (8 x 6), or with
    // the heads tiled, a 2 x 2 mosaic of them (16 x 12).
    void attention(const Json& dv) {
        const bool mosaic = dv.find("tile") != nullptr;
        const int H = mosaic ? 16 : 8, W = mosaic ? 12 : 6;
        wire::Snapshot s = snap("attn", CALIPER_NET_KIND_HEATMAP);
        std::vector<float> v((size_t)W * H);
        for (int i = 0; i < W * H; ++i) v[(size_t)i] = (float)i / (float)(W * H - 1);
        s.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {H, W}, v.data(), v.size() * 4);
        s.data_view = dv;
        s.axes = Json::array();
        auto axis = [&](const char* dim, int n, int size) {
            Json a = Json::object();
            a.set("dim", dim);
            a.set("start", 0);
            a.set("step", 1);
            a.set("count", n);
            a.set("size", size);
            s.axes.push(a);
        };
        if (mosaic) {
            axis("head", 4, 4);
            Json tile = Json::object();
            tile.set("dim", "head");
            tile.set("rows", 2);
            tile.set("cols", 2);
            s.tile = tile;
        }
        axis("query", 8, 8);
        axis("key", 6, 6);
        s.flags = CALIPER_NET_SNAP_AUTO_VMIN | CALIPER_NET_SNAP_AUTO_VMAX;
        s.stats = {0.0, 1.0};
        send(s);
    }

    // `steps` gives the step stamp of each value; without it the values have none.
    void append(const std::vector<float>& v, const std::vector<int64_t>& steps = {}) {
        const uint64_t start = series.size();
        series.insert(series.end(), v.begin(), v.end());
        series_steps.insert(series_steps.end(), steps.begin(), steps.end());
        send_series(start, v, steps);
    }

    // Retained values reach a later subscriber as its backfill (on SUBSCRIBE).
    void send_series(uint64_t start, const std::vector<float>& v, const std::vector<int64_t>& steps = {}) {
        if (!sub_of.count("loss")) return;
        wire::Series s;
        s.sub = sub_of.at("loss");
        s.view = "loss";
        s.start = start;
        s.total = std::max<uint64_t>(series.size(), start + v.size());
        s.stamp_ns = stamp_now();
        s.values = wire::Section::make("values", CALIPER_NET_DTYPE_F32, {(int64_t)v.size()}, v.data(), v.size() * 4);
        std::vector<int64_t> stamps;   // each step with its time
        for (const int64_t step : steps) stamps.insert(stamps.end(), {step, (int64_t)s.stamp_ns});
        if (!steps.empty())
            s.stamps = wire::Section::make("stamps", CALIPER_NET_DTYPE_I64, {(int64_t)steps.size(), 2}, stamps.data(),
                                           stamps.size() * sizeof(int64_t));
        send(s);
    }

private:
    static uint64_t stamp_now() {
        return caliper_load::now();
    }

    void add_view(uint64_t vid, const char* name, int kind, std::vector<std::pair<const char*, int>> dims) {
        Json v = Json::object();
        v.set("id", vid);
        v.set("name", name);
        v.set("kind", kind);
        Json sources = Json::array();
        if (!dims.empty()) {
            Json src = Json::object();
            src.set("name", "src");
            src.set("dtype", "f32");
            Json d = Json::array();
            for (auto& x : dims) {
                Json e = Json::object();
                e.set("name", x.first);
                e.set("size", x.second);
                d.push(e);
            }
            src.set("dims", d);
            sources.push(src);
        }
        v.set("sources", sources);
        views.push(v);
    }

    void send_views() {
        wire::Views v;
        v.session = id.id;
        v.views = script31 ? views_with_items() : views;
        v.timelines = timelines;
        send(v);
        if (script31) send_controls();
    }

    Json views_with_items() const {
        Json with = Json::array();
        for (const Json& e : views.items()) {
            Json x = e;
            const std::string name = x.find("name")->as_string();
            if (name == "loss") x.set("items", "step");
            if (name == "heat" || name == "pts") {
                Json src = x.find("sources")->at(0);
                Json dims = Json::array();
                for (size_t i = 0; i < src.find("dims")->size(); ++i) {
                    Json d = src.find("dims")->at(i);
                    if (i == 0) d.set("items", "samples");   // heat: rows; pts: the point dim
                    dims.push(d);
                }
                src.set("dims", dims);
                Json srcs = Json::array();
                srcs.push(src);
                x.set("sources", srcs);
            }
            with.push(x);
        }
        return with;
    }

public:
    void send_controls() {
        wire::Controls c;
        c.run.set("state", run_state);
        c.run.set("step", run_step);
        Json param = Json::object();
        param.set("name", "lr");
        param.set("type", CALIPER_NET_PARAM_NUMBER);
        param.set("value", lr);
        param.set("min", 1e-05);
        param.set("max", 0.1);
        param.set("log", true);
        c.params.push(param);
        Json action = Json::object();
        action.set("name", "save");
        action.set("running", false);
        action.set("queued", false);
        c.actions.push(action);
        send(c);
    }

private:
    void finish_ping(std::optional<uint32_t> nonce) {
        if (ping_received_) {
            ping_received_->set_value(nonce);
            ping_received_.reset();
        }
    }

    void finish_fence(bool replied) {
        if (pong_received_) {
            pong_received_->set_value(replied);
            pong_received_.reset();
        }
    }

    void on_control(const wire::Control& c) {
        controls_in.push_back(c);
        if (control_received) {
            control_received->set_value();
            control_received.reset();
        }
        if (defer_controls) return;
        wire::ControlReply r;
        r.request_id = c.request_id;
        r.op = c.op;
        r.name = c.name;
        r.status = CALIPER_NET_STATUS_OK;
        auto refuse = [&](const char* code, const char* msg) {
            r.status = CALIPER_NET_STATUS_ERROR;
            Json e = Json::object();
            e.set("code", code);
            e.set("message", msg);
            r.error = e;
            send(r);
        };
        if (c.op == CALIPER_NET_OP_PAUSE) {
            run_state = CALIPER_NET_RUN_PAUSED;
        } else if (c.op == CALIPER_NET_OP_RESUME) {
            run_state = CALIPER_NET_RUN_RUNNING;
        } else if (c.op == CALIPER_NET_OP_STEP) {
            run_state = CALIPER_NET_RUN_PAUSED;   // the step ran at once
        } else if (c.op == CALIPER_NET_OP_SET) {
            if (c.name != std::string("lr")) return refuse(CALIPER_NET_ERR_UNKNOWN_CONTROL, "no such parameter");
            if (!c.value.is_number()) return refuse(CALIPER_NET_ERR_BAD_VALUE, "lr is a number");
            lr = std::min(0.1, std::max(1e-05, c.value.as_double()));
            r.value = Json(lr);
        } else if (c.op == CALIPER_NET_OP_RUN) {
            if (c.name != std::string("save")) return refuse(CALIPER_NET_ERR_UNKNOWN_CONTROL, "no such action");
            r.status = CALIPER_NET_STATUS_QUEUED;
            send(r);
            ++saves;
            r.status = CALIPER_NET_STATUS_OK;
            r.message = "saved checkpoint " + std::to_string(saves);
        }
        send(r);
        send_controls();
    }

    void on_event(const wire::Event& e) {
        events.push_back(e);
        const Json* space = e.detail.find("space");
        if (!script31 || e.type != "select" || !space || !space->is_string()) return;
        wire::Selection sel;
        sel.space = space->as_string();
        sel.view = e.view;
        Json ids = Json::array(), rows = Json::array();
        if (const Json* items = e.detail.find("items"); items && items->is_array())
            for (const Json& x : items->items()) {
                sel.items.push(x);
                if (ids.size() < CALIPER_NET_MAX_DETAIL_ITEMS) {
                    ids.push(x);
                    Json row = Json::array();
                    row.push(x.as_double() * 0.5);
                    row.push(std::string("sample ") + std::to_string((int)x.as_double()));
                    rows.push(row);
                }
            }
        if (sel.items.size() > 0) {
            Json fields = Json::array();
            fields.push("score");
            fields.push("label");
            Json d = Json::object();
            d.set("fields", fields);
            d.set("items", ids);
            d.set("values", rows);
            sel.details = d;
        }
        send(sel);
    }

    void on_message(const caliper_net::Bytes& data) {
        wire::Message m;
        const wire::DecodeResult r = wire::decode(data.data(), data.size(), &m);
        if (!r.ok()) return;
        if (auto* hh = std::get_if<wire::Hello>(&m)) {
            ++hellos;
            hello_caps = hh->capabilities;
            if (allow_welcome && !allow_welcome()) return;
            if (drop_on_hello) {
                server_.reset();   // Destroy the transport without a WebSocket close frame.
                conn = 0;
                return;
            }
            if (!close_on_hello.empty()) {
                server_->close(conn, caliper_net::kClosePolicy, close_on_hello);
                return;
            }
            wire::Welcome w;
            w.role = empty_hub ? CALIPER_NET_ROLE_HUB : CALIPER_NET_ROLE_PRODUCER;
            if (!empty_hub) w.session = id.to_json();
            w.capabilities = welcome_caps;
            w.control = welcome_control;
            send(w);
            wire::Sessions s;
            if (!empty_hub) {
                wire::SessionInfo si{id, exited ? CALIPER_NET_SESSION_ENDED : CALIPER_NET_SESSION_LIVE, views.size()};
                Json entry = si.to_json();
                if (!welcome_caps.empty()) {
                    Json caps = Json::array();
                    for (const auto& c : welcome_caps) caps.push(c);
                    entry.set("capabilities", caps);
                }
                s.sessions.push(entry);
            }
            send(s);
            if (!empty_hub && auto_attach && !exited) send_views();
            if (hello_answered) {
                hello_answered->set_value();
                hello_answered.reset();
            }
        } else if (auto* a = std::get_if<wire::Attach>(&m)) {
            if (a->session == id.id && !exited) {
                send_views();
            } else {
                wire::Error e;
                e.code = CALIPER_NET_ERR_UNKNOWN_SESSION;
                send(e);
            }
        } else if (auto* s = std::get_if<wire::Subscribe>(&m)) {
            sub_of[s->view] = s->sub;
            ++subscribes[s->view];
            wire::ViewReply rep;
            rep.request_id = s->request_id;
            rep.sub = s->sub;
            rep.view = s->view;
            rep.data_view = Json::object();
            if (s->view == "attn") rep.data_view = attn_default();
            if (s->view == refuse_subscription) {
                // This answer to a different request must not open the route.
                auto other = rep;
                ++other.request_id;
                send(other);
                rep.data_view = Json();
                rep.error = Json::object();
                rep.error.set("code", CALIPER_NET_ERR_BAD_REQUEST);
            }
            send(rep);
            if (s->view == "loss" && !series.empty())   // the backfill, with the steps when each value has one
                send_series(0, series, series_steps.size() == series.size() ? series_steps : std::vector<int64_t>{});
        } else if (auto* un = std::get_if<wire::Unsubscribe>(&m)) {
            unsubscribed.push_back(un->sub);   // sub_of keeps it: what is in flight still goes
        } else if (auto* p = std::get_if<wire::Ping>(&m)) {
            if (conn == attempt_conn_ && attempts_ == ping_attempt_) finish_ping(p->nonce);
            if (answer_pings) send(wire::Pong{p->nonce});
        } else if (auto* po = std::get_if<wire::Pong>(&m)) {
            pongs.push_back(po->nonce);
            if (conn == fence_conn_ && po->nonce == fence_nonce_) finish_fence(true);
        } else if (auto* vr = std::get_if<wire::ViewRequest>(&m)) {
            // Resolved as asked, the source named or the first.
            view_requests.push_back(*vr);
            wire::ViewReply rep;
            rep.request_id = vr->request_id;
            rep.sub = vr->sub;
            rep.view = vr->view;
            rep.data_view = vr->data_view;
            if (!rep.data_view.has("source")) rep.data_view.set("source", "src");
            send(rep);
        } else if (auto* c = std::get_if<wire::Control>(&m)) {
            on_control(*c);
        } else if (auto* ev = std::get_if<wire::Event>(&m)) {
            on_event(*ev);
        } else if (auto* e = std::get_if<wire::Error>(&m)) {
            errors.push_back(e->code);
        } else if (auto* b = std::get_if<wire::Bye>(&m)) {
            byes.push_back(b->reason);
        }
    }

    void loop() {
        while (!stop_) {
            for (auto& e : server_->poll(5)) {
                using T = caliper_net::Event::Type;
                if (e.type == T::Request) {
                    attempt_conn_ = e.conn;
                    ++attempts_;
                    const int st = wire::upgrade_status(e.request, token, port());
                    if (st) server_->reject(e.conn, st);
                    else if (malformed_upgrade) server_->accept(e.conn, {{"bad header", "test"}});
                    else server_->accept(e.conn);
                } else if (e.type == T::Open) {
                    conn = e.conn;
                    sub_of.clear();
                } else if (e.type == T::Message && e.conn == conn) {
                    on_message(e.data);
                    if (!server_) {
                        finish_ping(std::nullopt);
                        finish_fence(false);
                        return;
                    }
                } else if (e.type == T::Closed) {
                    closes.push_back(e.code);
                    if (e.conn == attempt_conn_ && attempts_ == ping_attempt_) finish_ping(std::nullopt);
                    if (e.conn == fence_conn_) finish_fence(false);
                    if (e.conn == conn) conn = 0;
                }
            }
            std::deque<std::function<void()>> todo;
            {
                std::lock_guard<std::mutex> g(mu_);
                todo.swap(tasks_);
            }
            for (auto& t : todo) t();
        }
        finish_ping(std::nullopt);
        finish_fence(false);
    }

    caliper_net::ConnId attempt_conn_ = 0, fence_conn_ = 0;
    int attempts_ = 0, ping_attempt_ = 0;
    uint32_t fence_nonce_ = 0;
    std::shared_ptr<std::promise<std::optional<uint32_t>>> ping_received_;
    std::shared_ptr<std::promise<bool>> pong_received_;
    std::unique_ptr<caliper_net::Server> server_ = std::make_unique<caliper_net::Server>();
    uint16_t port_ = 0;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::mutex mu_;
    std::deque<std::function<void()>> tasks_;
};

}  // namespace live_net_test
