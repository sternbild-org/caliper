#include "../wire_frames.h"
#include "runtime/live/live_programs.h"
#include "protocol/net/hub.h"
#include "protocol/net/ws.h"
#include "protocol/net/ws_client.h"

#include <utility>

// ---- the hub and the capability "resources" ------------------------------------------------------------
namespace {
namespace hubres {

const std::string kToken = "hub_resource_token-0123456789abcdef";

struct Runner {
    std::unique_ptr<caliper_net::Hub> hub;
    std::thread thread;
    Runner() {
        caliper_net::HubOptions o;
        o.token = kToken;
        o.allow_control = true;
        hub = std::make_unique<caliper_net::Hub>(std::move(o));
        std::string err;
        REQUIRE_MESSAGE(hub->listen(&err), err);
        thread = std::thread([this] { hub->run(); });
    }
    ~Runner() {
        hub->stop();
        thread.join();
    }
    std::string url() const { return "ws://127.0.0.1:" + std::to_string(hub->port()) + "/v3/stream?token=" + kToken; }
};

// A peer that keeps each decoded message with the frame its sections point into.
struct Peer {
    caliper_net::Client client;
    std::vector<std::string> caps;
    bool producer = false;
    bool open = false, welcomed = false, closed = false;
    std::deque<std::pair<std::shared_ptr<caliper_net::Bytes>, Message>> inbox;

    void send(const Message& m) {
        std::vector<uint8_t> b;
        REQUIRE(encode(m, &b, nullptr, CALIPER_NET_MINOR_3_2));
        client.send(b.data(), b.size());
    }
    void poll() {
        for (auto& e : client.poll(0)) {
            if (e.type == caliper_net::Event::Type::Open) {
                open = true;
                Hello h;
                h.role = producer ? CALIPER_NET_ROLE_PRODUCER : CALIPER_NET_ROLE_VIEWER;
                h.capabilities = caps;
                if (producer) {
                    Identity id;
                    id.id = "clp-res";
                    id.script = "res.py";
                    id.pid = 9;
                    id.start_unix_ms = 1763200000000ull;
                    h.session = id.to_json();
                }
                send(h);
            } else if (e.type == caliper_net::Event::Type::Closed) {
                closed = true;
            } else if (e.type == caliper_net::Event::Type::Message) {
                auto buf = std::make_shared<caliper_net::Bytes>(std::move(e.data));
                Message m;
                if (!decode(buf->data(), buf->size(), &m).ok()) continue;
                if (auto* pi = std::get_if<Ping>(&m)) send(Pong{pi->nonce});
                if (producer && std::holds_alternative<Welcome>(m)) {
                    welcomed = true;
                    send(Views{});
                }
                inbox.emplace_back(buf, std::move(m));
            }
        }
    }
    template <typename T>
    std::vector<const T*> all() const {
        std::vector<const T*> v;
        for (const auto& x : inbox)
            if (auto* p = std::get_if<T>(&x.second)) v.push_back(p);
        return v;
    }
};

struct World {
    std::vector<std::unique_ptr<Peer>> peers;
    // Polls every peer until done() holds. A wait that does not end gets the long test notice.
    bool until(const std::function<bool()>& done) {
        for (;;) {
            for (auto& p : peers) p->poll();
            if (done()) return true;
            std::this_thread::yield();
        }
    }
    // Polls until the hub has sent everything it holds for each viewer: a PING answered by its PONG
    // comes after every message queued before it on the same connection.
    Peer& add(const Runner& h, std::vector<std::string> caps, bool producer) {
        peers.push_back(std::make_unique<Peer>());
        Peer& p = *peers.back();
        p.caps = std::move(caps);
        p.producer = producer;
        std::string err;
        REQUIRE_MESSAGE(p.client.connect(h.url(), &err), err);
        if (producer) REQUIRE(until([&] { return p.welcomed || p.closed; }));
        else REQUIRE(until([&] { return p.closed || (!p.all<Views>().empty() && p.all<Views>().back()->session); }));
        REQUIRE_FALSE(p.closed);
        return p;
    }
    void settle(Peer& v) {
        const uint32_t nonce = 4242 + (uint32_t)v.inbox.size();
        v.send(Ping{nonce});
        REQUIRE(until([&] {
            if (v.closed) return true;
            for (auto* x : v.all<Pong>())
                if (x->nonce == nonce) return true;
            return false;
        }));
        REQUIRE_FALSE(v.closed);
    }
};

Message golden(const char* name) {
    static std::vector<std::vector<uint8_t>> keep;
    keep.push_back(read_bytes(v32_dir() / (std::string(name) + ".bin")));
    Message m;
    REQUIRE(decode_bytes(keep.back(), &m).ok());
    return m;
}

Resource heads_at(uint64_t step, const std::vector<float>& values) {
    Resource r = std::get<Resource>(golden("resource_buffer"));
    static std::deque<std::vector<float>> keep;
    keep.push_back(values);
    r.step = step;
    r.count = (uint32_t)values.size();
    r.data = Section::make(CALIPER_NET_SECTION_RESOURCE, CALIPER_NET_DTYPE_U8, {(int64_t)(values.size() * 4)},
                           keep.back().data(), values.size() * 4);
    return r;
}

const Error* error_for(const Peer& v, uint32_t request_id) {
    for (auto* e : v.all<Error>())
        if (e->in_reply_to && *e->in_reply_to == CALIPER_NET_MSG_PROGRAM && e->request_id && *e->request_id == request_id)
            return e;
    return nullptr;
}

}  // namespace hubres
}  // namespace

TEST_CASE("net/hub 3.2: draw halves and resources reach the viewers that announced resources, and a late viewer gets the newest") {
    using namespace hubres;
    const std::vector<std::string> caps = {CALIPER_NET_CAP_PROGRAMS, CALIPER_NET_CAP_RESOURCES};
    Runner h;
    World w;
    Peer& p = w.add(h, caps, true);
    Peer& a = w.add(h, caps, false);
    Peer& b = w.add(h, {CALIPER_NET_CAP_PROGRAMS}, false);
    const auto welcome = a.all<Welcome>();
    REQUIRE(!welcome.empty());
    CHECK(std::count(welcome[0]->capabilities.begin(), welcome[0]->capabilities.end(), CALIPER_NET_CAP_RESOURCES) == 1);

    p.send(golden("program_set_piece_draw"));
    p.send(heads_at(1200, {1, 2, 3, 4}));
    REQUIRE(w.until([&] { return !a.all<Resource>().empty(); }));
    p.send(heads_at(1210, {5, 6}));
    REQUIRE(w.until([&] { return a.all<Resource>().back()->step == 1210; }));
    const auto relays = a.all<Program>();
    REQUIRE(relays.size() == 1);
    CHECK(relays[0]->request_id == 0);
    CHECK(relays[0]->draw);
    CHECK_FALSE(relays[0]->derive);
    const Resource* last = a.all<Resource>().back();
    CHECK(last->count == 2);
    REQUIRE(last->data.size == 8);
    float second = 0;
    std::memcpy(&second, last->data.data + 4, 4);
    CHECK(second == 6.0f);
    w.settle(b);
    CHECK(b.all<Resource>().empty());
    CHECK(b.all<Program>().empty());

    // A late viewer with resources gets the draw half and only the newest version; one without, neither.
    Peer& late = w.add(h, caps, false);
    Peer& late_none = w.add(h, {}, false);
    REQUIRE(w.until([&] { return !late.all<Resource>().empty(); }));
    w.settle(late);
    REQUIRE(late.all<Program>().size() == 1);
    REQUIRE(late.all<Resource>().size() == 1);
    CHECK(late.all<Resource>()[0]->step == 1210);
    w.settle(late_none);
    CHECK(late_none.all<Resource>().empty());

    // The same piece relayed again (the script's next attachment) keeps the newest version for a late viewer.
    p.send(golden("program_set_piece_draw"));
    REQUIRE(w.until([&] { return a.all<Program>().size() == 2; }));
    Peer& again = w.add(h, caps, false);
    REQUIRE(w.until([&] { return !again.all<Resource>().empty(); }));
    CHECK(again.all<Resource>()[0]->step == 1210);
    CHECK(again.all<Program>().size() == 1);

    // A removal reaches the viewers and drops what the hub keeps of the program.
    Program rm = std::get<Program>(golden("program_remove_piece"));
    p.send(rm);
    REQUIRE(w.until([&] { return a.all<Program>().size() == 3 && late.all<Program>().size() == 3; }));
    CHECK(a.all<Program>().back()->op == CALIPER_NET_PROGRAM_REMOVE);
    Peer& after = w.add(h, caps, false);
    w.settle(after);
    CHECK(after.all<Program>().empty());
    CHECK(after.all<Resource>().empty());
    // The hub publishes its counters at most every 20 ms: wait for them.
    CHECK(w.until([&] {
        const caliper_net::HubStats st = h.hub->stats();
        return st.resources_in == 2 && st.program_relays_in == 3 && st.retained_resource_bytes == 0;
    }));
}

TEST_CASE("net/hub 3.2: a resource in parts reaches a viewer whole and in order, and a broken version goes nowhere") {
    using namespace hubres;
    const std::vector<std::string> caps = {CALIPER_NET_CAP_PROGRAMS, CALIPER_NET_CAP_RESOURCES};
    Runner h;
    World w;
    Peer& p = w.add(h, caps, true);
    Peer& a = w.add(h, caps, false);
    auto part = [](int k, uint64_t version = 5) {
        Resource r = std::get<Resource>(golden(("resource_split_" + std::to_string(k)).c_str()));
        r.split->version = version;
        return r;
    };
    auto segments_at = [](const Peer& v) {
        std::vector<const Resource*> out;
        for (const Resource* r : v.all<Resource>())
            if (r->resource == "segments") out.push_back(r);
        return out;
    };
    // A part whose part 0 never came goes nowhere; parts 0 and 1 wait in the hub while a version in one
    // frame of another resource passes them.
    p.send(golden("resource_split_orphan"));
    p.send(part(0));
    p.send(part(1));
    p.send(heads_at(1200, {1, 2, 3, 4}));
    REQUIRE(w.until([&] { return !a.all<Resource>().empty(); }));
    w.settle(a);
    CHECK(segments_at(a).empty());
    p.send(part(2));
    REQUIRE(w.until([&] { return segments_at(a).size() == 3; }));
    SplitResources sr;
    WholeResource whole;
    std::string err;
    int wholes = 0;
    for (const Resource* r : segments_at(a)) {
        if (sr.add(*r, &whole, &err) == SplitResources::Result::Whole) ++wholes;
    }
    REQUIRE(wholes == 1);
    const std::vector<uint8_t> want = whole_segments();
    REQUIRE(whole.resource.data.size == want.size());
    CHECK(std::memcmp(whole.resource.data.data, want.data(), want.size()) == 0);
    // Parts out of order: part 2 refuses version 7, and its part 1 then has no part 0. Nothing reaches the viewer,
    // and the kept version stays the whole version 5.
    p.send(part(0, 7));
    p.send(part(2, 7));
    p.send(part(1, 7));
    REQUIRE(w.until([&] { return h.hub->stats().resource_parts_dropped == 3; }));
    w.settle(a);
    CHECK(segments_at(a).size() == 3);
    // A version that never completes: part 0 of version 8 is let go when a newer part 0 comes.
    p.send(part(0, 8));
    p.send(part(0, 9));
    p.send(part(1, 9));
    p.send(part(2, 9));
    REQUIRE(w.until([&] { return segments_at(a).size() == 6; }));
    CHECK(h.hub->stats().resource_versions_incomplete == 1);
    // A late viewer gets the newest whole version, its parts in order.
    Peer& late = w.add(h, caps, false);
    REQUIRE(w.until([&] { return segments_at(late).size() == 3; }));
    w.settle(late);
    const auto got = segments_at(late);
    REQUIRE(got.size() == 3);
    for (uint32_t k = 0; k < 3; ++k) {
        REQUIRE(got[k]->split);
        CHECK(got[k]->split->version == 9);
        CHECK(got[k]->split->part == k);
    }
    CHECK(late.all<Resource>().size() == 4);
    const caliper_net::HubStats st = h.hub->stats();
    CHECK(st.resources_in == 3);
    // The hub keeps the newest whole version of each resource as the frames it received: the
    // heads in one frame and the three parts of segments version 9.
    auto encoded = [](const Message& m) {
        std::vector<uint8_t> b;
        REQUIRE(encode(m, &b, nullptr, CALIPER_NET_MINOR_3_2));
        return (uint64_t)b.size();
    };
    CHECK(st.retained_resource_bytes ==
          encoded(heads_at(1200, {1, 2, 3, 4})) + encoded(part(0, 9)) + encoded(part(1, 9)) + encoded(part(2, 9)));
}

TEST_CASE("net/hub 3.2: a producer without resources has its RESOURCE and relays ignored") {
    using namespace hubres;
    const std::vector<std::string> caps = {CALIPER_NET_CAP_PROGRAMS, CALIPER_NET_CAP_RESOURCES};
    Runner h;
    World w;
    Peer& p = w.add(h, {CALIPER_NET_CAP_PROGRAMS}, true);
    Peer& a = w.add(h, caps, false);
    p.send(golden("program_set_piece_draw"));
    p.send(heads_at(5, {1}));
    w.settle(p);   // the hub read both before it answered the producer's PING
    w.settle(a);
    CHECK(h.hub->stats().resources_in == 0);
    CHECK(h.hub->stats().program_relays_in == 0);
    CHECK(a.all<Resource>().empty());
    CHECK(a.all<Program>().empty());
}

TEST_CASE("net/hub 3.2: an instance of a piece goes to a producer with resources, and is refused without") {
    using namespace hubres;
    const std::vector<std::string> caps = {CALIPER_NET_CAP_PROGRAMS, CALIPER_NET_CAP_RESOURCES};
    {
        Runner h;
        World w;
        Peer& p = w.add(h, {CALIPER_NET_CAP_PROGRAMS}, true);
        Peer& v = w.add(h, caps, false);
        Program inst = std::get<Program>(golden("program_set_piece"));
        inst.request_id = 41;
        v.send(inst);
        REQUIRE(w.until([&] { return error_for(v, 41) != nullptr; }));
        CHECK(error_for(v, 41)->code == CALIPER_NET_ERR_UNSUPPORTED);
        CHECK(p.all<Program>().empty());
    }
    {
        Runner h;
        World w;
        Peer& p = w.add(h, caps, true);
        Peer& plain = w.add(h, {CALIPER_NET_CAP_PROGRAMS}, false);
        Peer& v = w.add(h, caps, false);
        Program inst = std::get<Program>(golden("program_set_piece"));
        inst.request_id = 42;
        plain.send(inst);
        REQUIRE(w.until([&] { return error_for(plain, 42) != nullptr; }));
        CHECK(error_for(plain, 42)->code == CALIPER_NET_ERR_UNSUPPORTED);
        inst.request_id = 43;
        v.send(inst);
        REQUIRE(w.until([&] { return !p.all<Program>().empty(); }));
        const Program* got = p.all<Program>()[0];
        CHECK(got->request_id != 0);
        CHECK(got->piece.find("name")->as_string() == "head_bars");
        CHECK(got->derive);
        CHECK(got->draw);
        CHECK(got->common);
    }
}

// ---- the app's program sync and instances of pieces --------------------------------------------------------
namespace {
namespace syncres {

// A link that records what the sync sends; it takes pieces when told to.
struct FakeLink final : caliper_live::ProgramLink {
    bool pieces = false;
    uint64_t epoch_n = 1;
    uint32_t next = 1;
    std::vector<Program> sent;
    std::vector<caliper_live::ProgramAnswer> answers;   // the next take()
    bool ready() override { return true; }
    uint64_t epoch() override { return epoch_n; }
    uint32_t send(Program msg) override {
        msg.request_id = next++;
        sent.push_back(std::move(msg));
        return sent.back().request_id;
    }
    std::vector<caliper_live::ProgramAnswer> take() override { return std::exchange(answers, {}); }
    bool takes_pieces() override { return pieces; }

    // The status list of a script that runs `ids`.
    void answer_running(const std::vector<std::string>& ids) {
        caliper_live::ProgramAnswer a;
        a.programs = Json::array();
        for (const std::string& id : ids) {
            Json item = Json::object();
            item.set("id", id);
            item.set("state", "running");
            item.set("sha256", "sha-" + id);
            a.programs.push(std::move(item));
        }
        answers.push_back(std::move(a));
    }
    // The script or the hub refuses the last message of the program `id` with the error `limit`.
    void answer_limit(const std::string& id, const std::string& text) {
        caliper_live::ProgramAnswer a;
        for (const Program& m : sent)
            if (m.id == id) a.request_id = m.request_id;
        REQUIRE(a.request_id);
        a.error_code = CALIPER_NET_ERR_LIMIT;
        a.error_message = text;
        answers.push_back(std::move(a));
    }
};

const char* const kFull = "at most 16 programs installed";                  // the script
const char* const kBusy = "the producer send queue is busy; try again";     // the hub

std::vector<std::string> numbered(int first, int last) {
    std::vector<std::string> ids;
    for (int n = first; n <= last; ++n) ids.push_back("p" + std::to_string(n));
    return ids;
}

std::vector<caliper_live::WantedProgram> one_pass(const std::vector<std::string>& ids) {
    std::vector<caliper_live::WantedProgram> out;
    for (const std::string& id : ids) {
        caliper_live::WantedProgram w;
        w.id = id;
        w.kind = "pixels";
        w.sha256 = "sha-" + id;
        out.push_back(std::move(w));
    }
    return out;
}

caliper_live::WantedProgram instance(double gain) {
    const Program golden = std::get<Program>(hubres::golden("program_set_piece"));
    caliper_live::WantedProgram w;
    w.id = "heads";
    w.kind = "piece";
    w.panel = "bars";
    w.piece = golden.piece;
    w.sha256 = golden.piece.find("hash")->as_string().substr(7);
    w.manifest = golden.manifest;
    w.bind = golden.bind;
    w.segments = golden.segments;
    w.common = *golden.common;
    w.derive = *golden.derive;
    w.draw = *golden.draw;
    w.params = Json::object();
    w.params.set("gain", gain);
    return w;
}

}  // namespace syncres
}  // namespace

TEST_CASE("live programs: a removed program leaves its place before a new program goes out") {
    using namespace syncres;
    caliper_live::ProgramSync sync;
    FakeLink link;
    sync.want(one_pass(numbered(1, 16)));
    sync.poll(link);
    link.answer_running(numbered(1, 16));
    sync.poll(link);
    REQUIRE(link.sent.size() == 16);
    link.sent.clear();

    sync.want(one_pass(numbered(2, 17)));
    sync.poll(link);
    REQUIRE(link.sent.size() == 2);
    CHECK(link.sent[0].op == CALIPER_NET_PROGRAM_REMOVE);
    CHECK(link.sent[0].id == "p1");
    CHECK(link.sent[1].op == CALIPER_NET_PROGRAM_SET);
    CHECK(link.sent[1].id == "p17");
}

TEST_CASE("live programs: a program above the limit of the script is refused until another one leaves") {
    using namespace syncres;
    caliper_live::ProgramSync sync;
    FakeLink link;
    sync.want(one_pass(numbered(1, 17)));
    sync.poll(link);
    REQUIRE(link.sent.back().id == "p17");
    link.answer_running(numbered(1, 16));
    SUBCASE("the script refuses it") { link.answer_limit("p17", kFull); }
    SUBCASE("the hub is busy, and the script has no place either") { link.answer_limit("p17", kBusy); }
    sync.poll(link);
    CHECK(sync.records()[16].state == "refused");
    CHECK(sync.records()[16].error_code == "program.over_limits");
    CHECK(sync.records()[16].error_message.find("(limit)") != std::string::npos);

    // A later list of the script does not name the program. It stays refused and does not go out again.
    link.sent.clear();
    link.answer_running(numbered(1, 16));
    sync.poll(link);
    CHECK(link.sent.empty());
    CHECK(sync.records()[16].error_code == "program.over_limits");

    sync.want(one_pass(numbered(2, 17)));
    sync.poll(link);
    REQUIRE(link.sent.size() == 2);
    CHECK(link.sent[0].op == CALIPER_NET_PROGRAM_REMOVE);
    CHECK(link.sent[1].id == "p17");
    CHECK(sync.records()[15].state == "waiting");
    link.answer_running(numbered(2, 17));
    sync.poll(link);
    CHECK(sync.records()[15].state == "running");
    CHECK(sync.records()[15].error_code.empty());
}

TEST_CASE("live programs: a removal does not send a program again that runs after a refusal") {
    using namespace syncres;
    caliper_live::ProgramSync sync;
    FakeLink link;
    sync.want(one_pass(numbered(1, 17)));
    sync.poll(link);
    link.answer_running(numbered(1, 16));
    link.answer_limit("p17", kFull);
    sync.poll(link);
    REQUIRE(sync.records()[16].state == "refused");

    // The app attaches to a new script. Its list has p17 and not p1.
    link.epoch_n = 2;
    sync.poll(link);
    link.answer_running(numbered(2, 17));
    sync.poll(link);
    REQUIRE(sync.records()[16].state == "running");
    link.sent.clear();
    sync.want(one_pass(numbered(3, 17)));
    sync.poll(link);
    for (const Program& m : link.sent) CHECK(m.op == CALIPER_NET_PROGRAM_REMOVE);
    CHECK(sync.records()[14].state == "running");
}

TEST_CASE("live programs: a new program goes out again while the script has a place") {
    using namespace syncres;
    caliper_live::ProgramSync sync;
    FakeLink link;
    std::string text = kBusy;
    SUBCASE("the hub is busy") {}
    SUBCASE("the script holds programs that the app does not know yet") { text = kFull; }
    sync.want(one_pass(numbered(1, 2)));
    sync.poll(link);
    link.answer_running(numbered(1, 1));
    for (int sends = 1; sends < caliper_live::ProgramSync::kMaxSends; ++sends) {
        link.answer_limit("p2", text);
        link.sent.clear();
        sync.poll(link);
        REQUIRE(link.sent.size() == 1);
        CHECK(link.sent[0].id == "p2");
        CHECK(sync.records()[1].state == "waiting");
    }
    // The app cannot tell the two senders apart, thus it shows the text and no limit of the program.
    link.answer_limit("p2", text);
    link.sent.clear();
    sync.poll(link);
    CHECK(link.sent.empty());
    CHECK(sync.records()[1].state == "refused");
    CHECK(sync.records()[1].error_code == "program.unavailable");
    CHECK(sync.records()[1].error_message.find(text) != std::string::npos);
}

TEST_CASE("live programs: a list that names a removed program does not fill the script") {
    using namespace syncres;
    caliper_live::ProgramSync sync;
    FakeLink link;
    sync.want(one_pass(numbered(1, 16)));
    sync.poll(link);
    link.answer_running(numbered(1, 16));
    sync.poll(link);
    sync.want(one_pass(numbered(2, 17)));
    sync.poll(link);
    // The hub refuses p17 before the script answers the removal of p1.
    link.answer_limit("p17", kBusy);
    link.sent.clear();
    sync.poll(link);
    REQUIRE(link.sent.size() == 1);
    CHECK(link.sent[0].id == "p17");
    CHECK(sync.records()[15].state == "waiting");
}

TEST_CASE("live programs: a busy hub does not end the change of an installed program") {
    using namespace syncres;
    caliper_live::ProgramSync sync;
    FakeLink link;
    int last = 16;
    SUBCASE("the script holds 16 programs") {}
    SUBCASE("the script holds fewer programs") { last = 3; }
    std::vector<caliper_live::WantedProgram> programs = one_pass(numbered(1, last));
    for (auto& w : programs) {
        w.params = Json::object();
        w.params.set("gain", 1.0);
    }
    sync.want(programs);
    sync.poll(link);
    link.answer_running(numbered(1, last));
    sync.poll(link);

    // A new source of p1 and a new value of p2.
    programs[0].sha256 = "sha-new";
    programs[1].params.set("gain", 2.0);
    sync.want(programs);
    link.sent.clear();
    sync.poll(link);
    for (int busy = 0; busy < 2 * caliper_live::ProgramSync::kMaxSends; ++busy) {
        REQUIRE(link.sent.size() == 2);
        CHECK(link.sent[0].id == "p1");
        CHECK(link.sent[0].op == CALIPER_NET_PROGRAM_SET);
        CHECK(link.sent[0].sha256 == "sha-new");
        CHECK(link.sent[1].id == "p2");
        CHECK(link.sent[1].op == CALIPER_NET_PROGRAM_PARAMS);
        CHECK(sync.records()[0].state == "running");
        CHECK(sync.records()[0].error_code.empty());
        link.answer_limit("p1", kBusy);
        link.answer_limit("p2", kBusy);
        link.sent.clear();
        sync.poll(link);
    }
}

TEST_CASE("live programs: a removal that a busy hub refused goes out again") {
    using namespace syncres;
    caliper_live::ProgramSync sync;
    FakeLink link;
    sync.want(one_pass(numbered(1, 2)));
    sync.poll(link);
    link.answer_running(numbered(1, 2));
    sync.poll(link);
    sync.want(one_pass(numbered(2, 2)));
    link.sent.clear();
    sync.poll(link);
    REQUIRE(link.sent.size() == 1);
    link.answer_limit("p1", kBusy);

    SUBCASE("the program is still unwanted") {
        link.sent.clear();
        sync.poll(link);
        REQUIRE(link.sent.size() == 1);
        CHECK(link.sent[0].id == "p1");
        CHECK(link.sent[0].op == CALIPER_NET_PROGRAM_REMOVE);
    }
    SUBCASE("the page wants the program again") {
        sync.want(one_pass(numbered(1, 2)));
        link.sent.clear();
        sync.poll(link);
        REQUIRE(link.sent.size() == 1);
        CHECK(link.sent[0].op == CALIPER_NET_PROGRAM_SET);
    }
}

TEST_CASE("live programs: an instance of a piece goes out in the instance form, only to a script that takes pieces") {
    using namespace syncres;
    caliper_live::ProgramSync sync;
    FakeLink link;
    sync.want({instance(2.0)});
    sync.poll(link);
    CHECK(link.sent.empty());
    REQUIRE(sync.records().size() == 1);
    CHECK(sync.records()[0].state == "refused");
    CHECK(sync.records()[0].error_code == "program.resources_unavailable");
    const auto changes = sync.take_changes();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].change == "refused");

    // Once the script takes pieces, the set goes out once, as the golden frame's instance with its own request id.
    link.pieces = true;
    sync.poll(link);
    sync.poll(link);
    REQUIRE(link.sent.size() == 1);
    Program m = link.sent[0];
    CHECK(m.op == CALIPER_NET_PROGRAM_SET);
    CHECK(m.declaration.is_null());
    CHECK_FALSE(m.wgsl);
    CHECK_FALSE(m.sha256);
    std::vector<uint8_t> bytes;
    std::string err;
    REQUIRE(encode(Message(m), &bytes, &err, CALIPER_NET_MINOR_3_2));
    Message back;
    REQUIRE(decode_bytes(bytes, &back).ok());
    const Program& p = std::get<Program>(back);
    const Program golden = std::get<Program>(hubres::golden("program_set_piece"));
    CHECK(p.piece == golden.piece);
    CHECK(p.manifest == golden.manifest);
    CHECK(p.bind == golden.bind);
    CHECK(p.params == golden.params);
    CHECK(p.panel == golden.panel);
    CHECK(p.segments == golden.segments);
    CHECK(p.common == golden.common);
    CHECK(p.derive == golden.derive);
    CHECK(p.draw == golden.draw);

    // A new value alone goes out as op params; another binding sends the set again.
    sync.want({instance(3.0)});
    sync.poll(link);
    REQUIRE(link.sent.size() == 2);
    CHECK(link.sent[1].op == CALIPER_NET_PROGRAM_PARAMS);
    caliper_live::WantedProgram rebound = instance(3.0);
    rebound.bind.set("attn", "live:blocks.1.attn");
    sync.want({rebound});
    sync.poll(link);
    REQUIRE(link.sent.size() == 3);
    CHECK(link.sent[2].op == CALIPER_NET_PROGRAM_SET);
    CHECK(link.sent[2].bind.find("attn")->as_string() == "live:blocks.1.attn");
}
