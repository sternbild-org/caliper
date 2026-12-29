// The POSIX sender tests cover session lifetime, run controls and step reports.
#include "sending_support.h"
#include "test_viewer_helper.h"
#include "mnist/attach_rule.hpp"
#include "protocol/net/hub.h"
#include "protocol/net/net_sender.h"
#include "support/live_viewer.h"
#include "support/other_process.h"
#include <map>
#include <set>

namespace {

// The thread of the script in a case. At the end of the case, also after a failed check, the viewers and the run close
// before the join, because the run can hold the thread at a step.
struct ScriptThread {
    Run& run;
    std::vector<caliper_test::TestViewer*> viewers;
    std::thread thread;
    std::atomic<bool>* stop = nullptr;
    ~ScriptThread() {
        if (stop) stop->store(true);
        for (auto* viewer : viewers) viewer->close();
        run.close();
        if (thread.joinable()) thread.join();
    }
};

// A session that serves a scene, and a viewer with a subscription to it.
struct WatchedScene {
    Run session;
    caliper::Scene scene;
    caliper_test::TestViewer viewer;

    explicit WatchedScene(std::optional<double> max_rate = std::nullopt) {
        caliper::ServeOptions options;
        options.port = 0;
        options.script = "scene_test";
        session.serve(options);
        scene = session.scene("scene", true);
        REQUIRE(viewer.connect(session.stream_url()));
        subscribe(1, max_rate);
    }

    void subscribe(uint32_t sub, std::optional<double> max_rate = std::nullopt) {
        wire::Subscribe message;
        message.sub = sub;
        message.view = "scene";
        message.request_id = sub;
        message.max_rate = max_rate;
        REQUIRE(viewer.send(message));
        REQUIRE(viewer.wait_for<wire::SceneClear>(
            nullptr, [&](const wire::SceneClear& c) { return c.reset && c.sub == sub; }));
    }

    // The viewer reads nothing before next(). The images hold more bytes than the connection takes, thus each later
    // item waits in the session.
    void fill() {
        const std::vector<uint8_t> texels(2048 * 2048 * 4, 7);
        caliper::SceneImageOptions options;
        options.is_static = true;
        for (int i = 0; i < 4; ++i)
            REQUIRE(scene.image("fill/" + std::to_string(i),
                                caliper::TensorView::from_vector(texels, {2048, 2048, 4}), options));
    }

    void point(const std::string& path, double radius, bool is_static = false) {
        const std::vector<float> position = {0.0f, 0.0f, 0.0f};
        caliper::ScenePointsOptions options;
        options.radius = radius;
        options.is_static = is_static;
        options.rate_hz = 0.0;
        REQUIRE(scene.points(path, caliper::TensorView::from_vector(position, {1, 3}), options));
    }

    void camera(const std::string& path, double focal) {
        caliper::SceneCameraOptions options;
        options.fx = options.fy = focal;
        options.width = options.height = 1;
        REQUIRE(scene.camera(path, options));
    }

    void move(const std::string& path, float x, bool is_static = false) {
        REQUIRE(scene.transform(path, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, 0, 0, 1}, is_static));
    }

    // Reads up to the camera "end", which the case sets last, and writes one line for each item of the scene.
    std::vector<std::string> items() {
        std::vector<std::string> out;
        for (;;) {
            caliper_test::ReceivedFrame frame;
            REQUIRE(viewer.wait_for_any(&frame));
            if (const auto* c = std::get_if<wire::SceneClasses>(&frame.msg))
                out.push_back("classes " + c->classes.dump());
            if (const auto* c = std::get_if<wire::SceneClear>(&frame.msg)) out.push_back("clear " + c->path);
            if (const auto* t = std::get_if<wire::SceneTransforms>(&frame.msg)) {
                std::string line = t->is_static ? "static transforms" : "transforms";
                for (size_t i = 0; i < t->paths.size(); ++i) {
                    float x = 0.0f;
                    std::memcpy(&x, t->matrices.data + (i * 16 + 12) * sizeof(float), sizeof(x));
                    line += " " + t->paths[i] + "=" + std::to_string(std::lround(x));
                }
                out.push_back(line);
            }
            if (const auto* u = std::get_if<wire::SceneUpdate>(&frame.msg)) {
                if (u->path == "end") return out;
                if (const Json* value = u->params.find(u->part == CALIPER_NET_PART_CAMERA ? "fx" : "radius")) {
                    const std::string number = std::to_string(std::lround(value->as_double()));
                    out.push_back(u->part + " " + u->path + "=" + number);
                }
            }
        }
    }
};

// A hub that forwards the controls of its viewers, on its own thread.
struct ControlHub {
    caliper_net::Hub hub;
    std::string url;
    std::thread thread;
    ControlHub() : hub(options()) {
        std::string error;
        REQUIRE_MESSAGE(hub.listen(&error), error);
        url = "ws://127.0.0.1:" + std::to_string(hub.port()) + CALIPER_NET_PATH + "?" + CALIPER_NET_TOKEN_PARAM + "=" +
              options().token;
        thread = std::thread([this] { hub.run(); });
    }
    ~ControlHub() {
        hub.stop();
        if (thread.joinable()) thread.join();
    }
    static caliper_net::HubOptions options() {
        caliper_net::HubOptions options;
        options.port = 0;
        options.token = "token-of-a-control-hub";
        options.allow_control = true;
        return options;
    }
};

void attach_through_hub(caliper_test::TestViewer& viewer, const ControlHub& hub, const Run& session) {
    REQUIRE(viewer.connect(hub.url));
    REQUIRE(viewer.wait_for<wire::Sessions>(nullptr, [](const wire::Sessions& listed) { return !listed.list.empty(); }));
    wire::Attach attach;
    attach.session = session.session_id();
    REQUIRE(viewer.send(attach));
    REQUIRE(viewer.wait_for<wire::Controls>(nullptr));
}

// The error code of the reply to "set x to value", or "ok".
std::string set_x(caliper_test::TestViewer& viewer, uint32_t request_id, double value) {
    wire::Control control;
    control.request_id = request_id;
    control.op = CALIPER_NET_OP_SET;
    control.name = "x";
    control.value = Json(value);
    REQUIRE(viewer.send(control));
    wire::ControlReply reply;
    REQUIRE(viewer.wait_for<wire::ControlReply>(
        &reply, [&](const wire::ControlReply& r) { return r.request_id == request_id; }));
    return reply.status == CALIPER_NET_STATUS_OK ? reply.status : reply.error.find("code")->as_string();
}

Json json(const std::string& text) {
    Json value;
    std::string error;
    REQUIRE_MESSAGE(Json::parse(text.data(), text.size(), &value, &error), error);
    return value;
}

wire::Program program_set(uint32_t request_id, std::string sha256) {
    wire::Program program;
    program.request_id = request_id;
    program.op = CALIPER_NET_PROGRAM_SET;
    program.id = "p";
    const std::string declaration =
        R"({"inputs":[{"var":"w","source":"live:w"}],"output":{"kind":"pixels","width":8,"height":8}})";
    std::string parse_error;
    REQUIRE(Json::parse(declaration.data(), declaration.size(), &program.declaration, &parse_error));
    program.wgsl = "@compute @workgroup_size(1) fn main() {}";
    program.sha256 = std::move(sha256);
    return program;
}

// The error code for a GPU program with a wrong checksum: "forbidden" comes before the check of the program.
std::string set_program(caliper_test::TestViewer& viewer, uint32_t request_id) {
    REQUIRE(viewer.send(program_set(request_id, std::string(64, '0'))));
    wire::Error error;
    REQUIRE(viewer.wait_for<wire::Error>(
        &error, [&](const wire::Error& e) { return e.request_id == std::optional<uint32_t>(request_id); }));
    return error.code;
}

}  // namespace

bool network_viewer_starts_training();

void check_link_access(const std::filesystem::path& link_file) {
    struct stat st {};
    REQUIRE(::stat(link_file.c_str(), &st) == 0);
    CHECK((st.st_mode & 0777) == 0600);
}

// A program that streams one view. Each command shows a second view ('s') or closes the session ('x').
static int local_program(const char* root, const char* token) {
    Run session;
    caliper::LocalOptions lo;
    lo.session = token;
    lo.data_dir = root;
    session.open_local(lo);
    caliper::ShowOptions now;
    now.rate_hz = 0.0;
    float value = 1.5f;
    const auto view = caliper::TensorView::from_cpu(&value, caliper::DType::F32, {1, 1});
    if (!session.show(view, "first", now)) return 1;
    char reply = '!', command;
    if (!caliper_test::transfer(STDOUT_FILENO, &reply, true)) return 1;
    while (caliper_test::transfer(STDIN_FILENO, &command, false)) {
        value = 2.5f;
        if (command == 's' && !session.show(view, "second", now)) return 1;
        if (command == 'x') session.close_local();
        if (!caliper_test::transfer(STDOUT_FILENO, &reply, true)) return 1;
    }
    return 0;
}

static float shown_value(const void* segment) {
    const auto* header = static_cast<const CaliperLiveSegmentHeader*>(segment);
    const uint32_t slot = caliper_live::load_acquire(&header->published_slot);
    REQUIRE(slot < header->slot_count);
    return *reinterpret_cast<const float*>(static_cast<const uint8_t*>(segment) + header->slot_offset[slot]);
}

TEST_CASE("open_local: an invalid token is an argument error and makes no file") {
    const fs::path root = fs::path(CALIPER_CPP_TEST_SCRATCH_DIR) / "local_token_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    caliper::LocalOptions lo;
    lo.data_dir = root.string();
    Run run;
    for (const std::string& token : {std::string("bad/name"), std::string(21, 'a'), std::string("ab\0c", 4)}) {
        lo.session = token;
        CHECK_THROWS_AS(run.open_local(lo), std::invalid_argument);
        CHECK_FALSE(run.local_open());
    }
    CHECK_FALSE(fs::exists(root));
}

TEST_CASE("open_local: a viewer reports a killed program as lost, keeps its frame and frees its token") {
    const fs::path root = fs::path(CALIPER_CPP_TEST_SCRATCH_DIR) / "local_loss_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    const std::string token = "cpp-loss-" + std::to_string(getpid());
    const auto files = caliper_live::session_paths(caliper_live::sessions_dir(root.string()), token);
    caliper_test::OtherProcess program("--local-program", root.string(), token);
    program.expect_reply();
    std::string why;
    auto memory = caliper_test::read_session(root.string(), token, &why);
    REQUIRE_MESSAGE(memory, why);
    REQUIRE(memory.entry("first"));
    const auto frame = memory.segment(*memory.entry("first"));
    REQUIRE(frame);
    CHECK(shown_value(frame.get()) == 1.5f);

    caliper::LocalOptions lo;
    lo.session = token;
    lo.data_dir = root.string();
    Run next;
    CHECK_THROWS_AS(next.open_local(lo), std::runtime_error);
    CHECK(next.local_session_file().empty());

    // The record goes first, so no part of the report can come from it.
    REQUIRE(fs::remove(files.record));
    REQUIRE(kill(program.pid, SIGKILL) == 0);
    const int status = program.finish();
    REQUIRE(WIFSIGNALED(status));
    memory.connection->receive([](uint64_t, int, const std::string&) {});
    CHECK(memory.connection->ended());
    CHECK(memory.control->state == CALIPER_LIVE_SESSION_OPEN);   // no close, thus a loss
    CHECK(shown_value(frame.get()) == 1.5f);
    // No list ran, and the next program gets the token.
    REQUIRE_NOTHROW(next.open_local(lo));
    CHECK(fs::exists(files.record));
    CHECK(shown_value(frame.get()) == 1.5f);
    next.close_local();
    CHECK_FALSE(fs::exists(files.record));
    CHECK_FALSE(fs::exists(files.token));
}

TEST_CASE("open_local: a viewer gets a later view and sees a close as a close") {
    const fs::path root = fs::path(CALIPER_CPP_TEST_SCRATCH_DIR) / "local_close_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    const std::string token = "cpp-close-" + std::to_string(getpid());
    caliper_test::OtherProcess program("--local-program", root.string(), token);
    program.expect_reply();
    std::string why;
    auto memory = caliper_test::read_session(root.string(), token, &why);
    REQUIRE_MESSAGE(memory, why);
    CHECK_FALSE(memory.entry("second"));
    program.send('s');
    program.expect_reply();
    REQUIRE(memory.entry("second"));
    const auto frame = memory.segment(*memory.entry("second"));
    REQUIRE(frame);
    CHECK(shown_value(frame.get()) == 2.5f);
    program.send('x');
    program.expect_reply();
    memory.connection->receive([](uint64_t, int, const std::string&) {});
    CHECK(memory.connection->ended());
    CHECK(memory.control->state == CALIPER_LIVE_SESSION_CLOSED);
    CHECK(shown_value(frame.get()) == 2.5f);
}

TEST_CASE("mnist_train attach mode starts for any macOS viewer and for a Linux local reader") {
    Run sess;
    caliper::LocalOptions lo;
    lo.write_session_file = false;
    sess.open_local(lo);
    caliper::ServeOptions so;
    so.port = 0;
    so.script = "attach_rule_test";
    sess.serve(so);
    CHECK_FALSE(mnist::attach_ready(sess));

    // VIEWS with a session confirms the attachment of a WebSocket viewer.
    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(sess.stream_url()));
    wire::Views views;
    REQUIRE(viewer.wait_for<wire::Views>(&views, [](const wire::Views& v) { return v.session.has_value(); }));
    REQUIRE(sess.attached() > 0);
    CHECK_FALSE(sess.local_attached());
    CHECK(mnist::attach_ready(sess) == network_viewer_starts_training());
    viewer.close();
    sess.close();
}

TEST_CASE("connect() streams views and 3.2 piece scenes through caliper_net::Hub") {
    caliper_net::HubOptions hopt;
    hopt.port = 0;
    hopt.token = "hub-test-token-0123456789a";
    hopt.allow_control = true;
    caliper_net::Hub hub(hopt);
    std::string herr;
    REQUIRE_MESSAGE(hub.listen(&herr), herr);
    std::thread hub_thread([&]() { hub.run(); });
    struct HubGuard {
        caliper_net::Hub& h;
        std::thread& t;
        ~HubGuard() {
            h.stop();
            if (t.joinable()) t.join();
        }
    } hub_guard{hub, hub_thread};
    const std::string hub_ws = "ws://127.0.0.1:" + std::to_string(hub.port()) + CALIPER_NET_PATH + "?" +
                               CALIPER_NET_TOKEN_PARAM + "=" + hopt.token;

    Run sess;
    caliper::ConnectOptions conn_opts;
    conn_opts.script = "hub_producer";
    sess.connect(hub_ws, conn_opts);
    // The hub's session list identifies this producer before the viewer subscribes.
    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(hub_ws));

    wire::Sessions sessions;
    REQUIRE(viewer.wait_for<wire::Sessions>(
        &sessions, [&](const wire::Sessions& s) { return !s.list.empty(); }));
    const std::string sid = sessions.list[0].identity.id;
    CHECK(sid == sess.session_id());

    std::vector<float> mat = {7.0f, 8.0f, 9.0f, 10.0f};
    caliper::ShowOptions show_now;
    show_now.rate_hz = 0.0;
    sess.show(caliper::TensorView::from_vector(mat, {2, 2}), "weights", show_now);
    auto sc = sess.scene("sim", true);
    std::vector<float> pts = {0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f};
    caliper::ScenePointsOptions sp_now;
    sp_now.rate_hz = 0.0;
    sc.points("cloud", caliper::TensorView::from_vector(pts, {2, 3}), sp_now);

    wire::Attach att;
    att.session = sid;
    REQUIRE(viewer.send(att));

    wire::Views views;
    REQUIRE(viewer.wait_for<wire::Views>(&views, [](const wire::Views& v) { return v.list.size() >= 2; }));

    wire::Subscribe sub;
    sub.sub = 1;
    sub.view = "weights";
    sub.request_id = 1;
    REQUIRE(viewer.send(sub));

    wire::Snapshot sn;
    std::shared_ptr<const caliper_net::Bytes> raw;
    REQUIRE(viewer.wait_for<wire::Snapshot>(&sn, [](const wire::Snapshot& s) { return s.view == "weights"; }, &raw));
    float vals[4];
    std::memcpy(vals, sn.data.data, sizeof(vals));
    CHECK(vals[0] == doctest::Approx(7.0f));
    CHECK(vals[3] == doctest::Approx(10.0f));

    viewer.close();
    sess.disconnect();
    sess.close();
}

TEST_CASE("a data view request with the name of another view leaves the subscription as it is") {
    Run session;
    caliper::ServeOptions options;
    options.port = 0;
    options.script = "view_request_test";
    session.serve(options);
    caliper::ShowOptions now;
    now.rate_hz = 0.0;
    const auto show = [&](const std::string& name, std::vector<float> values) {
        REQUIRE(session.show(caliper::TensorView::from_vector(values, {2, 2}), name, now));
    };
    show("weights", {1, 2, 3, 4});
    show("gradients", {5, 6, 7, 8});

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(session.stream_url()));
    wire::Subscribe subscribe;
    subscribe.sub = 1;
    subscribe.view = "weights";
    subscribe.request_id = 1;
    subscribe.data_view = json(R"({"index": {"row": [1, 2]}})");
    REQUIRE(viewer.send(subscribe));
    wire::Snapshot snapshot;
    std::shared_ptr<const caliper_net::Bytes> raw;
    REQUIRE(viewer.wait_for<wire::Snapshot>(&snapshot, nullptr, &raw));
    REQUIRE(snapshot.data.shape == std::vector<int64_t>{1, 2});

    wire::ViewRequest request;
    request.request_id = 2;
    request.sub = 1;
    request.view = "gradients";
    REQUIRE(viewer.send(request));
    wire::ViewReply reply;
    REQUIRE(viewer.wait_for<wire::ViewReply>(&reply, [](const wire::ViewReply& r) { return r.request_id == 2; }));
    REQUIRE(reply.error.is_object());
    CHECK(reply.error.find("code")->as_string() == CALIPER_NET_ERR_BAD_REQUEST);

    show("gradients", {5, 6, 7, 8});
    show("weights", {1, 2, 30, 40});
    REQUIRE(viewer.wait_for<wire::Snapshot>(&snapshot, nullptr, &raw));
    CHECK(snapshot.view == "weights");
    CHECK(snapshot.data.shape == std::vector<int64_t>{1, 2});
    float first = 0.0f;
    std::memcpy(&first, snapshot.data.data, sizeof(first));
    CHECK(first == 30.0f);
}

TEST_CASE("a series subscriber receives at most the retained values that its data view asks for") {
    Run session;
    caliper::ServeOptions options;
    options.port = 0;
    options.script = "backfill_test";
    session.serve(options);
    for (int i = 0; i < 5; ++i) REQUIRE(session.series(double(i), "loss"));

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(session.stream_url()));
    // The index of the first value and the count of the values that a subscription receives up to `total`.
    const auto received = [&](uint32_t sub, uint64_t total) {
        std::pair<uint64_t, int64_t> out{total, 0};
        for (wire::Series part; out.first + uint64_t(out.second) < total || !out.second;) {
            REQUIRE(viewer.wait_for<wire::Series>(&part, [&](const wire::Series& s) { return s.sub == sub; }));
            if (!out.second) out.first = part.start;
            out.second += part.values.count();
        }
        return out;
    };
    const std::map<uint32_t, std::string> data_views = {
        {1, R"({"budget": {"max_backfill": 0}})"}, {2, R"({"budget": {"max_backfill": 2}})"}, {3, "{}"}};
    for (const auto& [sub, data_view] : data_views) {
        wire::Subscribe subscribe;
        subscribe.sub = sub;
        subscribe.view = "loss";
        subscribe.request_id = sub;
        subscribe.data_view = json(data_view);
        REQUIRE(viewer.send(subscribe));
        REQUIRE(viewer.wait_for<wire::ViewReply>(
            nullptr, [&, id = sub](const wire::ViewReply& r) { return r.request_id == id && r.error.is_null(); }));
    }
    REQUIRE(session.series(5.0, "loss"));
    CHECK(received(1, 6) == std::pair<uint64_t, int64_t>{5, 1});
    CHECK(received(2, 6) == std::pair<uint64_t, int64_t>{3, 3});
    CHECK(received(3, 6) == std::pair<uint64_t, int64_t>{0, 6});

    // A new data view of an open subscription.
    wire::ViewRequest request;
    request.request_id = 4;
    request.sub = 3;
    request.view = "loss";
    request.data_view = json(R"({"budget": {"max_backfill": 1}})");
    REQUIRE(viewer.send(request));
    CHECK(received(3, 6) == std::pair<uint64_t, int64_t>{5, 1});
}

TEST_CASE("run controls: an integer parameter takes a whole number, also with a fraction part of zero") {
    Run session;
    caliper::ServeOptions options;
    options.port = 0;
    options.script = "integer_test";
    options.control = true;
    session.serve(options);
    auto parameter = session.param("x", int64_t{1});
    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(caliper::detail::control_stream_url(session)));
    REQUIRE(viewer.wait_for<wire::Controls>(nullptr));

    uint32_t request = 0;
    const auto set = [&](const char* number) {
        wire::Control control;
        control.request_id = ++request;
        control.op = CALIPER_NET_OP_SET;
        control.name = "x";
        control.value = json(number);
        REQUIRE(viewer.send(control));
        wire::ControlReply reply;
        REQUIRE(viewer.wait_for<wire::ControlReply>(
            &reply, [&](const wire::ControlReply& r) { return r.request_id == request; }));
        return reply.error.is_null() ? reply.value.dump() : reply.error.find("code")->as_string();
    };
    CHECK(set("64") == "64");
    CHECK(set("65.0") == "65");
    CHECK(set("6.6e1") == "66");
    CHECK(set("-9007199254740992.0") == "-9007199254740992");
    CHECK(parameter.value() == -9007199254740992);
    for (const char* number : {"64.5", "9007199254740993", "9007199254740994.0", "1e300", "true", "\"64\""}) {
        CAPTURE(number);
        CHECK(set(number) == CALIPER_NET_ERR_BAD_VALUE);
    }
}

TEST_CASE("a newer class table replaces the one that waits for a subscriber") {
    WatchedScene watched;
    watched.fill();
    REQUIRE(watched.scene.classes({{5, "car", {}}, {6, "road", {}}}));
    REQUIRE(watched.scene.classes({{5, "tree", {}}}, /*is_static=*/true));
    watched.camera("end", 1);
    const auto items = watched.items();
    REQUIRE(items.size() == 1);
    CHECK(items[0].find("tree") != std::string::npos);
    CHECK(items[0].find("car") == std::string::npos);
}

TEST_CASE("the entity transforms that wait for a subscriber merge into the newest of each path") {
    WatchedScene watched;
    watched.fill();
    watched.move("floor", 7, /*is_static=*/true);
    for (int x = 1; x <= 3; ++x) {
        watched.move("robot", static_cast<float>(x));
        watched.move("robot/arm", static_cast<float>(10 * x));
    }
    watched.camera("end", 1);
    CHECK(watched.items() == std::vector<std::string>{"static transforms floor=7", "transforms robot=3 robot/arm=30"});
}

TEST_CASE("a newer update replaces the one of its entity part that waits for a subscriber") {
    WatchedScene watched;
    watched.fill();
    for (int k = 1; k <= 2; ++k) {
        watched.camera("eye", 100 * k);
        watched.point("wall", 10 * k, /*is_static=*/true);
        watched.point("dust", k);
    }
    watched.camera("end", 1);
    CHECK(watched.items() == std::vector<std::string>{"camera eye=200", "points wall=20", "points dust=2"});
}

TEST_CASE("a clear drops the updates and entity transforms that wait before it") {
    WatchedScene watched;
    watched.fill();
    watched.move("robot", 1);
    watched.move("robot/base", 2, /*is_static=*/true);
    watched.point("robot/body", 3);
    watched.point("robot/frame", 4, /*is_static=*/true);
    watched.point("dust", 5);
    REQUIRE(watched.scene.clear("robot"));
    watched.move("robot/arm", 6);
    watched.camera("end", 1);
    CHECK(watched.items() ==
          std::vector<std::string>{"clear robot", "static transforms robot/base=2", "transforms robot/arm=6",
                                   "points robot/frame=4", "points dust=5"});
}

TEST_CASE("the newest update of an entity part waits until the subscription can take it") {
    WatchedScene watched(/*max_rate=*/10.0);
    watched.point("dust", 1);
    watched.point("dust", 2);
    watched.point("dust", 3);
    // The time between two pings is longer than the interval of the subscription. Thus the second ping ends a wait for
    // an update that does not come.
    double newest = 0.0;
    for (int pings = 0; newest != 3.0 && pings < 2;) {
        caliper_test::ReceivedFrame frame;
        REQUIRE(watched.viewer.wait_for_any(&frame));
        if (std::holds_alternative<wire::Ping>(frame.msg)) ++pings;
        if (const auto* u = std::get_if<wire::SceneUpdate>(&frame.msg)) newest = u->params.find("radius")->as_double();
    }
    CHECK(newest == 3.0);
}

TEST_CASE("each of two subscriptions of a connection receives a batch of a scene as a whole") {
    WatchedScene watched;
    watched.subscribe(2);
    watched.fill();
    // Each subscription receives the resources of the image and then its update.
    std::map<uint32_t, int> images;
    std::set<std::pair<std::string, uint32_t>> parts;
    while (images[1] + images[2] < 8) {
        caliper_test::ReceivedFrame frame;
        REQUIRE(watched.viewer.wait_for_any(&frame));
        if (const auto* r = std::get_if<wire::Resource>(&frame.msg)) {
            CHECK(parts.insert({r->program + " " + r->resource, r->split ? r->split->part : 0}).second);
        }
        if (const auto* u = std::get_if<wire::SceneUpdate>(&frame.msg)) {
            CHECK(parts == std::set<std::pair<std::string, uint32_t>>{
                               {*u->program + " info", 0}, {*u->program + " pixels", 0}, {*u->program + " pixels", 1}});
            parts.clear();
            ++images[u->sub];
        }
    }
    CHECK(images[1] == 4);
    CHECK(images[2] == 4);
}

TEST_CASE("a scene refuses a batch that its resource cannot hold before a viewer subscribes") {
    Run session;
    caliper::Scene scene = session.scene("scene", true);
    // A point takes 32 bytes in the resource, and a resource holds at most CALIPER_NET_RESOURCE_VERSION_MAX_BYTES.
    const int64_t points = CALIPER_NET_RESOURCE_VERSION_MAX_BYTES / 32 + 1;
    const std::vector<float> positions(static_cast<size_t>(points) * 3);
    const auto view = caliper::TensorView::from_vector(positions, {points, 3});
    CHECK_THROWS_AS(scene.points("cloud", view), std::invalid_argument);
}

TEST_CASE("run controls: disconnect releases the last upstream route and retains a listener pause") {
    bool keep_listener = false;
    SUBCASE("A connect-only session loses its last route") {}
    SUBCASE("A listener remains after upstream disconnect") { keep_listener = true; }

    caliper_net::HubOptions options;
    options.port = 0;
    options.token = "pause-route-test-token";
    options.allow_control = true;
    caliper_net::Hub hub(options);
    std::string error;
    REQUIRE_MESSAGE(hub.listen(&error), error);
    struct HubGuard {
        caliper_net::Hub& hub;
        std::thread thread;
        ~HubGuard() { hub.stop(); if (thread.joinable()) thread.join(); }
    } hub_guard{hub, std::thread([&] { hub.run(); })};
    const std::string hub_url = "ws://127.0.0.1:" + std::to_string(hub.port()) + CALIPER_NET_PATH + "?" +
                                CALIPER_NET_TOKEN_PARAM + "=" + options.token;

    Run session;
    if (keep_listener) {
        caliper::ServeOptions serve;
        serve.port = 0;
        session.serve(serve);
    }
    session.connect(hub_url);
    session.step(1);
    caliper_test::TestViewer hub_viewer, local_viewer;
    REQUIRE(hub_viewer.connect(hub_url));
    wire::Sessions sessions;
    REQUIRE(hub_viewer.wait_for<wire::Sessions>(&sessions, [](const wire::Sessions& listed) {
        return !listed.list.empty();
    }));
    wire::Attach attach;
    attach.session = session.session_id();
    REQUIRE(hub_viewer.send(attach));
    wire::Controls initial;
    REQUIRE(hub_viewer.wait_for<wire::Controls>(&initial));
    REQUIRE(session.pause());

    std::mutex mu;
    std::condition_variable cv;
    bool returned = false;
    ScriptThread trainer{session, {&hub_viewer, &local_viewer}, std::thread([&] {
        session.step(2);
        std::lock_guard<std::mutex> lock(mu);
        returned = true;
        cv.notify_all();
    })};
    wire::Controls paused;
    REQUIRE(hub_viewer.wait_for<wire::Controls>(&paused, [](const wire::Controls& controls) {
        return caliper_test::controls_run_state(controls) == CALIPER_NET_RUN_PAUSED;
    }));
    session.disconnect();
    if (keep_listener) {
        wire::Welcome welcome;
        REQUIRE(local_viewer.connect(caliper::detail::control_stream_url(session), &welcome));
        REQUIRE(welcome.control.value_or(false));
        wire::Controls retained;
        REQUIRE(local_viewer.wait_for<wire::Controls>(&retained, [](const wire::Controls& controls) {
            return caliper_test::controls_run_state(controls) == CALIPER_NET_RUN_PAUSED;
        }));
        {
            std::lock_guard<std::mutex> lock(mu);
            CHECK_FALSE(returned);
        }
        wire::Control resume;
        resume.request_id = 1;
        resume.op = CALIPER_NET_OP_RESUME;
        REQUIRE(local_viewer.send(resume));
        wire::ControlReply reply;
        REQUIRE(local_viewer.wait_for<wire::ControlReply>(&reply, [](const wire::ControlReply& outcome) {
            return outcome.request_id == 1;
        }));
        REQUIRE(reply.status == CALIPER_NET_STATUS_OK);
    }
    std::unique_lock<std::mutex> lock(mu);
    cv.wait(lock, [&] { return returned; });
    CHECK_FALSE(session.paused());
}

TEST_CASE("run controls: explicit zero grace releases a pause without a controller") {
    int grace = 0;
    SUBCASE("Zero") {}
    SUBCASE("Negative grace clamps to zero") { grace = -1; }
    Run session;
    caliper::ServeOptions options;
    options.port = 0;
    session.serve(options);
    session.step(1);
    session.set_release_grace_ms(grace);
    REQUIRE(session.pause());
    session.step(2);
    CHECK_FALSE(session.paused());
}

TEST_CASE("run controls: sender separates earlier series delivery from later appends") {
    const std::string token = "pause-series-boundary-token";
    wire::Identity identity;
    identity.id = "clp-pause-series-boundary";
    identity.script = "series";
    identity.pid = 1;
    identity.start_unix_ms = 1;
    caliper_net::NetSender sender(0, token, "", identity.to_json().dump(), "{}", {}, 1,
                                 CALIPER_NET_SERIES_RETAIN_MIN, CALIPER_NET_HANDSHAKE_TIMEOUT_MS,
                                 CALIPER_NET_PING_INTERVAL_MS, CALIPER_NET_IDLE_TIMEOUT_MS);
    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect("ws://127.0.0.1:" + std::to_string(sender.port()) +
                           CALIPER_NET_PATH + "?" + CALIPER_NET_TOKEN_PARAM + "=" + token));
    caliper_net::ConnId connection = 0;
    while (!connection) {
        for (const auto& event : sender.wait_control(-1))
            if (event.kind == "attached") connection = event.conn;
    }
    REQUIRE(sender.sub_open_json(connection, 1, "loss", CALIPER_NET_KIND_SERIES, 0, Json::object(), 60, 0));

    sender.begin_data_wait(std::map<std::string, uint64_t>{{"loss", 1}});
    CHECK(sender.data_pending(true));
    const float earlier = 1.0f;
    sender.series_append_values("loss", &earlier, 1, 1);
    wire::Series first;
    REQUIRE(viewer.wait_for<wire::Series>(&first));
    CHECK(first.start == 0);
    CHECK(first.total == 1);
    CHECK_FALSE(sender.data_pending(true));
    sender.reset_data_wait();

    sender.begin_data_wait();
    const float later = 2.0f;
    sender.series_append_values("loss", &later, 1, 2);
    CHECK_FALSE(sender.data_pending(true));
    wire::Series second;
    REQUIRE(viewer.wait_for<wire::Series>(&second));
    CHECK(second.start == 1);
    CHECK(second.total == 2);
}

TEST_CASE("run controls: the token of a connection decides whether it can control the run") {
    const std::string watch = "watch-token", control = "control-token";
    wire::Identity identity;
    identity.id = "clp-two-tokens";
    identity.script = "tokens";
    identity.pid = 1;
    identity.start_unix_ms = 1;
    const auto make = [&](const std::string& control_token) {
        auto sender = std::make_unique<caliper_net::NetSender>(
            0, watch, control_token, identity.to_json().dump(), "{}",
            std::vector<std::tuple<std::string, std::string, std::string>>{}, 2, CALIPER_NET_SERIES_RETAIN_MIN,
            CALIPER_NET_HANDSHAKE_TIMEOUT_MS, CALIPER_NET_PING_INTERVAL_MS, CALIPER_NET_IDLE_TIMEOUT_MS);
        sender->enable_controls(true);
        return sender;
    };
    const auto url = [](const caliper_net::NetSender& sender, const std::string& token) {
        return "ws://127.0.0.1:" + std::to_string(sender.port()) + CALIPER_NET_PATH + "?" + CALIPER_NET_TOKEN_PARAM +
               "=" + token;
    };
    const auto attached = [](caliper_net::NetSender& sender) {
        for (;;)
            for (const auto& event : sender.wait_control(-1))
                if (event.kind == "attached") return event.conn;
    };
    const auto sender = make(control);
    caliper_test::TestViewer watcher, controller;
    wire::Welcome welcome;
    REQUIRE(watcher.connect(url(*sender, watch), &welcome));
    CHECK(welcome.control == std::optional<bool>(false));
    CHECK_FALSE(sender->peer_may_control(attached(*sender)));
    REQUIRE(controller.connect(url(*sender, control), &welcome));
    CHECK(welcome.control == std::optional<bool>(true));
    CHECK(sender->peer_may_control(attached(*sender)));
    CHECK(sender->controllers_count() == 1);

    // A sender without a control token admits nobody with an empty one.
    const auto read_only = make("");
    for (const std::string& token : {std::string(), control, watch + control}) {
        caliper_test::TestViewer refused;
        CHECK_FALSE(refused.connect(url(*read_only, token)));
    }
}

TEST_CASE("run controls: the public link of serve() only watches, and its control link controls the run") {
    Run sess;
    caliper::ServeOptions sopts;
    sopts.port = 0;
    sopts.control_token = "control-token-of-the-host";
    sess.serve(sopts);
    REQUIRE(sess.serving());

    auto x = sess.param("x", 1.0);

    const auto set_x = [](caliper_test::TestViewer& viewer) {
        wire::Control c;
        c.request_id = 1;
        c.op = CALIPER_NET_OP_SET;
        c.name = "x";
        c.value = Json(2.0);
        REQUIRE(viewer.send(c));
        wire::ControlReply reply;
        REQUIRE(viewer.wait_for<wire::ControlReply>(&reply, [](const wire::ControlReply& r) { return r.request_id == 1; }));
        return reply;
    };
    caliper_test::TestViewer watcher, controller;
    wire::Welcome welcome;
    REQUIRE(watcher.connect(sess.stream_url(), &welcome));
    CHECK(welcome.control == std::optional<bool>(false));
    const wire::ControlReply refused = set_x(watcher);
    CHECK(refused.status == CALIPER_NET_STATUS_ERROR);
    CHECK(refused.error.find("code")->as_string() == CALIPER_NET_ERR_FORBIDDEN);
    CHECK(x.value() == doctest::Approx(1.0));
    wire::Program program;
    program.request_id = 2;
    program.op = CALIPER_NET_PROGRAM_REMOVE;
    program.id = "none";
    REQUIRE(watcher.send(program));
    wire::Error error;
    REQUIRE(watcher.wait_for<wire::Error>(&error));
    CHECK(error.code == CALIPER_NET_ERR_FORBIDDEN);

    REQUIRE(controller.connect("ws://127.0.0.1:" + std::to_string(sess.port()) + CALIPER_NET_PATH +
                                   "?token=" + sopts.control_token, &welcome));
    CHECK(welcome.control == std::optional<bool>(true));
    CHECK(set_x(controller).status == CALIPER_NET_STATUS_OK);
    CHECK(x.value() == doctest::Approx(2.0));
}

TEST_CASE("run controls: the control option of connect() decides on the controls that a hub forwards") {
    bool allowed = false;
    SUBCASE("allowed") { allowed = true; }
    SUBCASE("refused") {}
    caliper::ConnectOptions options;
    options.control = allowed;
    ControlHub hub;
    Run session;
    auto x = session.param("x", 1.0);
    session.connect(hub.url, options);
    caliper_test::TestViewer viewer;
    attach_through_hub(viewer, hub, session);
    const std::string answer = allowed ? CALIPER_NET_STATUS_OK : CALIPER_NET_ERR_FORBIDDEN;
    const std::string program_answer = allowed ? CALIPER_NET_ERR_BAD_REQUEST : CALIPER_NET_ERR_FORBIDDEN;
    CHECK(set_x(viewer, 1, 2.0) == answer);
    CHECK(x.value() == doctest::Approx(allowed ? 2.0 : 1.0));
    CHECK(set_program(viewer, 2) == program_answer);
}

TEST_CASE("the session refuses a piece with a buffer count above 32 bits") {
    std::string count, state;
    SUBCASE("the greatest count of 32 bits") { count = "4294967295", state = "waiting"; }
    // The low 32 bits of the other two counts are 0 and 5.
    SUBCASE("2^32") { count = "4294967296", state = "refused"; }
    SUBCASE("2^32 + 5") { count = "4294967301", state = "refused"; }
    CAPTURE(count);

    Run session;
    caliper::ServeOptions serve;
    serve.port = 0;
    serve.control = true;
    session.serve(serve);
    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(caliper::detail::control_stream_url(session)));
    // No tensor has the name of the input, thus an accepted piece waits and no producer loads.
    const auto parsed = [](const std::string& text) {
        Json value;
        std::string error;
        REQUIRE(Json::parse(text.data(), text.size(), &value, &error));
        return value;
    };
    wire::Program program;
    program.request_id = 1;
    program.op = CALIPER_NET_PROGRAM_SET;
    program.id = "p";
    program.piece = parsed(R"({"name":"p","version":1,"hash":"sha256:)" + std::string(64, '0') + R"("})");
    program.manifest = parsed(R"({"inputs":[{"name":"w"}],"resources":[{"id":"r","kind":"buffer","element":"f32","count":)" +
                              count + R"(}],"derive":{"passes":[{"entry":"run","writes":["r"]}]}})");
    program.bind = parsed(R"({"w":"live:w"})");
    program.derive = "@compute @workgroup_size(1) fn run() {}";
    REQUIRE(viewer.send(program));
    wire::ProgramState reply;
    REQUIRE(viewer.wait_for<wire::ProgramState>(
        &reply, [](const wire::ProgramState& s) { return s.request_id == std::optional<uint32_t>(1); }));
    REQUIRE(reply.programs.size() == 1);
    const Json& item = reply.programs.at(0);
    CHECK(item.find("state")->as_string() == state);
    if (state == "refused") {
        REQUIRE(item.find("error")->is_object());
        CHECK(item.find("error")->find("code")->as_string() == "program.bad_resource");
    }
    CHECK_FALSE(session.producer_loaded());
}

TEST_CASE("run controls: a new control setting counts for the connections that are open") {
    bool first = false;
    SUBCASE("a grant") {}
    SUBCASE("a refusal") { first = true; }
    ControlHub hub;
    Run session;
    auto x = session.param("x", 1.0);
    caliper::ConnectOptions upstream;
    upstream.control = first;
    session.connect(hub.url, upstream);
    caliper::ServeOptions serve;
    serve.port = 0;
    serve.control = first;
    session.serve(serve);
    caliper_test::TestViewer through_hub, controller, watcher;
    attach_through_hub(through_hub, hub, session);
    REQUIRE(controller.connect(caliper::detail::control_stream_url(session)));
    REQUIRE(watcher.connect(session.stream_url()));

    const auto check = [&](uint32_t request_id, bool allowed) {
        const std::string expected = allowed ? CALIPER_NET_STATUS_OK : CALIPER_NET_ERR_FORBIDDEN;
        const double before = x.value();
        CHECK(set_x(through_hub, request_id, before + 1.0) == expected);
        CHECK(set_x(controller, request_id, before + 2.0) == expected);
        CHECK(x.value() == doctest::Approx(allowed ? before + 2.0 : before));
        const std::string program_answer = allowed ? CALIPER_NET_ERR_BAD_REQUEST : CALIPER_NET_ERR_FORBIDDEN;
        CHECK(set_program(through_hub, request_id + 1) == program_answer);
        CHECK(set_x(watcher, request_id, 9.0) == CALIPER_NET_ERR_FORBIDDEN);   // the watch token never controls
    };
    check(1, first);
    serve.control = !first;
    session.serve(serve);
    check(3, !first);
}

TEST_CASE("run controls: a viewer with session_control learns the control setting of a session") {
    bool first = false;
    SUBCASE("a session that refuses control, then allows it") {}
    SUBCASE("a session that allows control, then refuses it") { first = true; }
    ControlHub hub;
    Run session;
    auto x = session.param("x", 1.0);
    caliper::ConnectOptions upstream;
    upstream.control = first;
    session.connect(hub.url, upstream);
    caliper::ServeOptions serve;
    serve.control = first;
    session.serve(serve);

    const std::vector<std::string> older{CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_TEXT_PARAMS,
                                         CALIPER_NET_CAP_FINISHED_RUNS};
    std::vector<std::string> newer = older;
    newer.push_back(CALIPER_NET_CAP_SESSION_CONTROL);
    caliper_test::TestViewer hub_newer(newer), hub_older(older), direct_newer(newer), direct_older(older);
    for (auto* viewer : {&hub_newer, &hub_older}) {
        REQUIRE(viewer->connect(hub.url));
        REQUIRE(viewer->wait_for<wire::Sessions>(nullptr, [](const wire::Sessions& s) { return !s.list.empty(); }));
        wire::Attach attach;
        attach.session = session.session_id();
        REQUIRE(viewer->send(attach));
    }
    for (auto* viewer : {&direct_newer, &direct_older})
        REQUIRE(viewer->connect(caliper::detail::control_stream_url(session)));

    // The answer to a parameter that does not exist changes nothing in the run. It arrives after the CONTROLS of
    // the attachment, and after those of a new setting. A viewer without the capability never gets the key.
    const std::string answers[] = {CALIPER_NET_ERR_FORBIDDEN, CALIPER_NET_ERR_UNKNOWN_CONTROL};
    std::map<caliper_test::TestViewer*, std::optional<bool>> key;
    const auto check = [&](bool allowed) {
        for (auto* viewer : {&hub_newer, &direct_newer, &hub_older, &direct_older}) {
            INFO(std::string(allowed ? "allowed" : "refused"), viewer == &hub_newer || viewer == &hub_older ? ", hub" : ", direct link");
            wire::Control control;
            control.request_id = 1;
            control.op = CALIPER_NET_OP_SET;
            control.name = "absent";
            control.value = Json(2.0);
            REQUIRE(viewer->send(control));
            for (std::optional<wire::ControlReply> reply; !reply;) {
                caliper_test::ReceivedFrame frame;
                REQUIRE(viewer->wait_for_any(&frame));
                if (const auto* controls = std::get_if<wire::Controls>(&frame.msg)) key[viewer] = controls->control;
                if (const auto* answer = std::get_if<wire::ControlReply>(&frame.msg)) {
                    reply = *answer;
                    REQUIRE(reply->error.find("code"));
                    CHECK(reply->error.find("code")->as_string() == answers[allowed]);
                }
            }
            const bool newer = viewer == &hub_newer || viewer == &direct_newer;
            REQUIRE(key.count(viewer) == 1);
            CHECK((key[viewer] == (newer && !allowed ? std::optional<bool>(false) : std::nullopt)));
        }
    };
    check(first);
    serve.control = !first;
    session.serve(serve);
    check(!first);
}

TEST_CASE("run controls: a call without the control option keeps the setting of the session") {
    ControlHub hub;
    Run session;
    auto x = session.param("x", 1.0);
    caliper::ServeOptions serve;
    caliper::ConnectOptions upstream;
    SUBCASE("serve() refuses control, then connect()") {
        serve.control = false;
        session.serve(serve);
        session.connect(hub.url, upstream);
    }
    SUBCASE("connect() refuses control, then serve()") {
        upstream.control = false;
        session.connect(hub.url, upstream);
        session.serve(serve);
    }
    caliper_test::TestViewer through_hub, controller;
    attach_through_hub(through_hub, hub, session);
    REQUIRE(controller.connect(caliper::detail::control_stream_url(session)));
    CHECK(set_x(through_hub, 1, 2.0) == CALIPER_NET_ERR_FORBIDDEN);
    CHECK(set_program(through_hub, 2) == CALIPER_NET_ERR_FORBIDDEN);
    CHECK(set_x(controller, 1, 3.0) == CALIPER_NET_ERR_FORBIDDEN);
    CHECK(x.value() == doctest::Approx(1.0));
}

TEST_CASE("run controls: a call without the programs option keeps the setting of the session") {
    ControlHub hub;
    Run session;
    auto x = session.param("x", 1.0);
    caliper::ServeOptions serve;
    caliper::ConnectOptions upstream;
    SUBCASE("serve() refuses programs, then connect()") {
        serve.programs = false;
        session.serve(serve);
        session.connect(hub.url, upstream);
    }
    SUBCASE("connect() refuses programs, then serve()") {
        upstream.programs = false;
        session.connect(hub.url, upstream);
        session.serve(serve);
    }
    SUBCASE("enable_programs() refuses programs, then both calls") {
        session.enable_programs(false);
        session.serve(serve);
        session.connect(hub.url, upstream);
    }
    caliper_test::TestViewer through_hub, controller;
    attach_through_hub(through_hub, hub, session);
    REQUIRE(controller.connect(caliper::detail::control_stream_url(session)));
    CHECK(set_program(through_hub, 1) == CALIPER_NET_ERR_UNSUPPORTED);
    CHECK(set_program(controller, 1) == CALIPER_NET_ERR_UNSUPPORTED);
}

TEST_CASE("run controls: a new programs setting counts for the connections that are open") {
    ControlHub hub;
    Run session;
    auto x = session.param("x", 1.0);
    session.enable_programs(false);
    caliper::ServeOptions serve;
    session.serve(serve);
    session.connect(hub.url, {});
    caliper_test::TestViewer through_hub, controller;
    attach_through_hub(through_hub, hub, session);
    REQUIRE(controller.connect(caliper::detail::control_stream_url(session)));

    // The hub has the change before the reply to "set", because both leave the session in this order.
    const auto check = [&](uint32_t request_id, const std::string& answer) {
        for (auto* viewer : {&through_hub, &controller}) {
            REQUIRE(set_x(*viewer, request_id, 2.0) == CALIPER_NET_STATUS_OK);
            REQUIRE(set_program(*viewer, request_id + 1) == answer);
        }
    };
    check(1, CALIPER_NET_ERR_UNSUPPORTED);
    session.enable_programs(true);
    check(3, CALIPER_NET_ERR_BAD_REQUEST);   // the check of the checksum, thus the session takes programs
    // The session states its programs after each start. Its end removes them.
    const auto unrequested = [](const wire::ProgramState& s) { return !s.request_id; };
    wire::ProgramState state;
    REQUIRE(controller.wait_for<wire::ProgramState>(&state, unrequested));
    CHECK(state.programs.size() == 0);
    REQUIRE(controller.send(program_set(5, "a896fc385b468ad1df5c8ee8d8470121efa07e464a1c3049c665332cdc297912")));
    REQUIRE(controller.wait_for<wire::ProgramState>(
        &state, [](const wire::ProgramState& s) { return s.request_id == std::optional<uint32_t>(5); }));
    CHECK(state.programs.size() == 1);
    serve.programs = false;
    session.serve(serve);
    check(7, CALIPER_NET_ERR_UNSUPPORTED);
    session.enable_programs(true);
    REQUIRE(controller.wait_for<wire::ProgramState>(&state, unrequested));
    CHECK(state.programs.size() == 0);
    check(9, CALIPER_NET_ERR_BAD_REQUEST);
}

TEST_CASE("run controls: param validation, checkpoint timing, actions, pause/step/resume, route loss, control=false, items") {
    std::mutex sel_mu;
    std::condition_variable sel_cv;
    std::optional<std::vector<int64_t>> last_sel;
    Run sess;
    caliper::ServeOptions serve_opts;
    serve_opts.port = 0;
    serve_opts.script = "ctl_test";
    serve_opts.control = true;
    sess.serve(serve_opts);

    caliper::ParamOptions lr_opts;
    lr_opts.min = 0.001;
    lr_opts.max = 1.0;
    lr_opts.log = true;
    auto lr = sess.param("lr", 0.01, lr_opts);
    caliper::ParamOptions k_opts;
    k_opts.min = 1.0;
    k_opts.max = 10.0;
    auto k = sess.param("k", int64_t(4), k_opts);
    auto flag = sess.param("flag", false);
    caliper::ParamOptions mode_opts;
    mode_opts.choices = {"sgd", "adam"};
    auto mode = sess.param("mode", "sgd", mode_opts);
    auto note = sess.param("note", "init");

    std::vector<std::string> action_log;
    auto a1 = sess.action("first", [&]() {
        action_log.push_back("first");
        return std::string("done-1");
    });
    auto a2 = sess.action("second", [&]() {
        action_log.push_back("second");
        return std::string("done-2");
    });

    caliper::ItemSpaceOptions sp_opts;
    sp_opts.on_select = [&](const std::vector<int64_t>& ids) {
        {
            std::lock_guard<std::mutex> lk(sel_mu);
            last_sel = ids;
        }
        sel_cv.notify_one();
    };
    auto sp = sess.items("batch", sp_opts);
    caliper::SeriesOptions loss_opts;
    loss_opts.items = "batch";
    sess.series(1.0, "loss", loss_opts);

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(caliper::detail::control_stream_url(sess)));
    wire::Controls init_ctl;
    REQUIRE(viewer.wait_for<wire::Controls>(&init_ctl));
    CHECK(caliper_test::controls_run_state(init_ctl) == CALIPER_NET_RUN_NONE);

    // Before first step(): OP_PAUSE returns unsupported, OP_SET applies immediately
    {
        wire::Control cp;
        cp.request_id = 1;
        cp.op = CALIPER_NET_OP_PAUSE;
        REQUIRE(viewer.send(cp));
        wire::ControlReply rep;
        REQUIRE(viewer.wait_for<wire::ControlReply>(&rep, [](const wire::ControlReply& r) { return r.request_id == 1; }));
        CHECK(rep.status == CALIPER_NET_STATUS_ERROR);
        CHECK(rep.error.find("code")->as_string() == CALIPER_NET_ERR_UNSUPPORTED);
    }
    {
        wire::Control cs;
        cs.request_id = 2;
        cs.op = CALIPER_NET_OP_SET;
        cs.name = "lr";
        cs.value = Json(5.0);  // clamped to max 1.0
        REQUIRE(viewer.send(cs));
        wire::ControlReply rep;
        REQUIRE(viewer.wait_for<wire::ControlReply>(&rep, [](const wire::ControlReply& r) { return r.request_id == 2; }));
        CHECK(rep.status == CALIPER_NET_STATUS_OK);
        CHECK(lr.value() == doctest::Approx(1.0));
    }
    // Bad choice returns bad_value
    {
        wire::Control cb;
        cb.request_id = 3;
        cb.op = CALIPER_NET_OP_SET;
        cb.name = "mode";
        cb.value = Json("rmsprop");
        REQUIRE(viewer.send(cb));
        wire::ControlReply rep;
        REQUIRE(viewer.wait_for<wire::ControlReply>(&rep, [](const wire::ControlReply& r) { return r.request_id == 3; }));
        CHECK(rep.status == CALIPER_NET_STATUS_ERROR);
        CHECK(rep.error.find("code")->as_string() == CALIPER_NET_ERR_BAD_VALUE);
    }

    // First step transitions state to running
    sess.step();
    CHECK(sess.current_step() == 1);

    // After first step(): OP_SET is pending & coalesces until step()
    {
        wire::Control c1, c2, c3, c4;
        c1.request_id = 10;
        c1.op = CALIPER_NET_OP_SET;
        c1.name = "lr";
        c1.value = Json(0.2);
        c2.request_id = 11;
        c2.op = CALIPER_NET_OP_SET;
        c2.name = "lr";
        c2.value = Json(0.05);
        c3.request_id = 12;
        c3.op = CALIPER_NET_OP_SET;
        c3.name = "k";
        c3.value = Json(int64_t(99));  // clamped to 10
        c4.request_id = 13;
        c4.op = CALIPER_NET_OP_SET;
        c4.name = "flag";
        c4.value = Json(true);
        REQUIRE(viewer.send(c1));
        REQUIRE(viewer.send(c2));
        REQUIRE(viewer.send(c3));
        REQUIRE(viewer.send(c4));

        for (uint32_t rid : {10u, 11u, 12u, 13u}) {
            wire::ControlReply rep;
            REQUIRE(viewer.wait_for<wire::ControlReply>(&rep, [rid](const wire::ControlReply& r) {
                return r.request_id == rid;
            }));
            CHECK(rep.status == CALIPER_NET_STATUS_OK);
        }
        CHECK(lr.value() == doctest::Approx(1.0));
        REQUIRE(lr.pending().has_value());
        CHECK(*lr.pending() == doctest::Approx(0.05));
    }

    // Queue FIFO actions
    {
        wire::Control r1, r2;
        r1.request_id = 20;
        r1.op = CALIPER_NET_OP_RUN;
        r1.name = "first";
        r2.request_id = 21;
        r2.op = CALIPER_NET_OP_RUN;
        r2.name = "second";
        REQUIRE(viewer.send(r1));
        REQUIRE(viewer.send(r2));
        for (uint32_t rid : {20u, 21u}) {
            wire::ControlReply rep;
            REQUIRE(viewer.wait_for<wire::ControlReply>(&rep, [rid](const wire::ControlReply& r) {
                return r.request_id == rid;
            }));
            CHECK(rep.status == CALIPER_NET_STATUS_QUEUED);
        }
    }

    // Execute step(): applies params and runs FIFO actions
    sess.step();
    CHECK(lr.value() == doctest::Approx(0.05));
    CHECK_FALSE(lr.pending().has_value());
    CHECK(k.value() == 10);
    CHECK(flag.value() == true);
    CHECK(action_log == std::vector<std::string>{"first", "second"});
    {
        wire::ControlReply d1, d2;
        REQUIRE(viewer.wait_for<wire::ControlReply>(&d1, [](const wire::ControlReply& r) {
            return r.request_id == 20 && r.status == CALIPER_NET_STATUS_OK;
        }));
        CHECK(d1.message.value_or("") == "done-1");
        REQUIRE(viewer.wait_for<wire::ControlReply>(&d2, [](const wire::ControlReply& r) {
            return r.request_id == 21 && r.status == CALIPER_NET_STATUS_OK;
        }));
        CHECK(d2.message.value_or("") == "done-2");
    }

    // Bidirectional selection via EVENT select -> ItemSpace & script select() -> SELECTION
    {
        wire::Event ev;
        ev.view = "loss";
        ev.type = CALIPER_NET_EVENT_SELECT;
        ev.detail = Json::object();
        ev.detail.set("space", "batch");
        Json idx = Json::array();
        idx.push(int64_t(7));
        idx.push(int64_t(2));
        idx.push(int64_t(7));
        ev.detail.set("items", std::move(idx));
        REQUIRE(viewer.send(ev));
        wire::Selection sm;
        REQUIRE(viewer.wait_for<wire::Selection>(
            &sm, [](const wire::Selection& s) { return s.space == "batch" && s.items.size() == 2; }));
        CHECK(caliper_test::json_i64_vec(sm.items) == std::vector<int64_t>{2, 7});
        CHECK(sp.selection() == std::vector<int64_t>{2, 7});
        // The viewer can receive SELECTION before on_select runs.
        {
            std::unique_lock<std::mutex> lk(sel_mu);
            sel_cv.wait(lk, [&] { return last_sel.has_value(); });
            CHECK(*last_sel == std::vector<int64_t>{2, 7});
        }

        sp.select({4, 9});
        wire::Selection sm2;
        REQUIRE(viewer.wait_for<wire::Selection>(&sm2, [](const wire::Selection& s) {
            return s.space == "batch" && caliper_test::json_i64_vec(s.items) == std::vector<int64_t>{4, 9};
        }));
    }

    // Pause, step(2), and controller reconnection
    {
        std::atomic<int> steps_done{0};
        std::atomic<bool> in_step{false};
        std::atomic<bool> stop_train{false};
        std::mutex step_mu;
        std::condition_variable step_cv;
        caliper_test::TestViewer reconnected_viewer;
        ScriptThread trainer{sess, {&viewer, &reconnected_viewer}, std::thread([&]() {
            while (!stop_train.load()) {
                in_step.store(true, std::memory_order_release);
                sess.step();
                in_step.store(false, std::memory_order_release);
                {
                    std::lock_guard<std::mutex> lk(step_mu);
                    steps_done.fetch_add(1, std::memory_order_release);
                }
                step_cv.notify_all();
            }
        }), &stop_train};

        auto accept = [&](caliper_test::TestViewer& peer, const wire::Control& control) {
            REQUIRE(peer.send(control));
            wire::ControlReply reply;
            REQUIRE(peer.wait_for<wire::ControlReply>(
                &reply, [&](const wire::ControlReply& r) { return r.request_id == control.request_id; }));
            REQUIRE(reply.status == CALIPER_NET_STATUS_OK);
        };
        wire::Control cp;
        cp.request_id = 30;
        cp.op = CALIPER_NET_OP_PAUSE;
        accept(viewer, cp);
        wire::Controls paused_ctl;
        REQUIRE(viewer.wait_for<wire::Controls>(
            &paused_ctl,
            [](const wire::Controls& c) { return caliper_test::controls_run_state(c) == CALIPER_NET_RUN_PAUSED; }));
        CHECK(sess.paused());
        CHECK(in_step.load(std::memory_order_acquire));
        const int at_pause = steps_done.load(std::memory_order_acquire);
        const auto paused_step = caliper_test::controls_run_step(paused_ctl);
        REQUIRE(paused_step.has_value());

        // Service a live parameter update while paused to confirm the trainer is blocked inside wait_while_paused()
        // without advancing steps_done.
        wire::Control set_while_paused;
        set_while_paused.request_id = 301;
        set_while_paused.op = CALIPER_NET_OP_SET;
        set_while_paused.name = "flag";
        set_while_paused.value = Json(false);
        accept(viewer, set_while_paused);
        wire::Controls applied_ctl;
        REQUIRE(viewer.wait_for<wire::Controls>(
            &applied_ctl,
            [](const wire::Controls& c) {
                if (caliper_test::controls_run_state(c) != CALIPER_NET_RUN_PAUSED) return false;
                for (const auto& param : c.params.items()) {
                    const auto* name = param.find("name");
                    const auto* value = param.find("value");
                    if (name && name->as_string() == "flag" && !param.find("pending") &&
                        value && value->is_bool() && !value->as_bool()) return true;
                }
                return false;
            }));
        CHECK(caliper_test::controls_run_step(applied_ctl) == paused_step);
        CHECK_FALSE(flag.value());
        CHECK(steps_done.load(std::memory_order_acquire) == at_pause);

        // Advance exactly 2 steps while paused
        wire::Control cst;
        cst.request_id = 31;
        cst.op = CALIPER_NET_OP_STEP;
        cst.count = 2;
        accept(viewer, cst);
        wire::Controls repaused;
        REQUIRE(viewer.wait_for<wire::Controls>(
            &repaused,
            [&](const wire::Controls& c) {
                const auto step = caliper_test::controls_run_step(c);
                return caliper_test::controls_run_state(c) == CALIPER_NET_RUN_PAUSED &&
                       step && *step > *paused_step;
            }));
        CHECK(caliper_test::controls_run_step(repaused) == *paused_step + 2);
        CHECK(steps_done.load(std::memory_order_acquire) == at_pause + 2);

        // A controller can reconnect while the server route retains the pause.
        viewer.close();
        wire::Welcome reconnect_welcome;
        REQUIRE(reconnected_viewer.connect(caliper::detail::control_stream_url(sess), &reconnect_welcome));
        REQUIRE(reconnect_welcome.control.value_or(false));
        wire::Views reconnect_views;
        REQUIRE(reconnected_viewer.wait_for<wire::Views>(&reconnect_views));
        wire::Controls retained;
        REQUIRE(reconnected_viewer.wait_for<wire::Controls>(
            &retained, [](const wire::Controls& c) {
                return caliper_test::controls_run_state(c) == CALIPER_NET_RUN_PAUSED;
            }));
        CHECK(steps_done.load(std::memory_order_acquire) == at_pause + 2);
        CHECK(caliper_test::controls_run_step(retained) == caliper_test::controls_run_step(repaused));
        cp.request_id = 32;
        cp.op = CALIPER_NET_OP_RESUME;
        accept(reconnected_viewer, cp);
        {
            std::unique_lock<std::mutex> lk(step_mu);
            step_cv.wait(lk, [&] { return steps_done.load(std::memory_order_acquire) > at_pause + 2; });
        }
        CHECK(steps_done.load(std::memory_order_acquire) > at_pause + 2);
    }

    // control = false refuses CONTROL with forbidden
    {
        Run ro;
        caliper::ServeOptions ro_opts;
        ro_opts.port = 0;
        ro_opts.script = "readonly_test";
        ro_opts.control = false;
        ro.serve(ro_opts);
        auto p = ro.param("x", 1.0);
        caliper_test::TestViewer v2;
        wire::Welcome w;
        REQUIRE(v2.connect(caliper::detail::control_stream_url(ro), &w));
        CHECK(w.control.value_or(true) == false);

        wire::Control c;
        c.request_id = 1;
        c.op = CALIPER_NET_OP_SET;
        c.name = "x";
        c.value = Json(2.0);
        REQUIRE(v2.send(c));
        wire::ControlReply rep;
        REQUIRE(v2.wait_for<wire::ControlReply>(&rep, [](const wire::ControlReply& r) { return r.request_id == 1; }));
        CHECK(rep.status == CALIPER_NET_STATUS_ERROR);
        CHECK(rep.error.find("code")->as_string() == CALIPER_NET_ERR_FORBIDDEN);
        CHECK(p.value() == doctest::Approx(1.0));
        v2.close();
        ro.close();
    }
}

TEST_CASE("run controls: a held run has the step of its newest data") {
    // The script calls step() first or last in its loop, or gives the number of the step. In each case the data that it
    // sent before the checkpoint has the step at which the run holds. The rate of the picture allows one snapshot, but
    // the step that ends in a hold takes one more.
    enum class Loop { First, Last, Numbered };
    Loop loop = Loop::First;
    SUBCASE("step() is the first call") {}
    SUBCASE("step() is the last call") { loop = Loop::Last; }
    SUBCASE("The script numbers its steps") { loop = Loop::Numbered; }
    constexpr int64_t kSteps = 8, kPause = 3;

    Run sess;
    caliper::ServeOptions so;
    so.port = 0;
    sess.serve(so);
    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(caliper::detail::control_stream_url(sess)));

    const std::array<float, 4> pixels{1, 2, 3, 4};
    caliper::ShowOptions picture;
    picture.rate_hz = 0.001;

    ScriptThread script{sess, {&viewer}, std::thread([&] {
        for (int64_t i = 0; i < kSteps; ++i) {
            if (loop == Loop::First) sess.step();
            if (loop == Loop::Numbered) sess.step(i);
            sess.series(1.0, "value");
            sess.show(caliper::TensorView::from_cpu(pixels.data(), caliper::DType::F32, {2, 2}), "picture",
                      picture);
            if (sess.current_step() == kPause) sess.pause();
            if (loop == Loop::Last) sess.step();
        }
    })};

    // A row of stamps holds the step and the time of a value.
    auto step_of = [](const wire::Section& stamps, size_t at) {
        REQUIRE(stamps.size >= at + 2 * sizeof(int64_t));
        int64_t step = 0;
        std::memcpy(&step, stamps.data + at, sizeof(step));
        return step;
    };
    auto newest = [&](const wire::Series& series) {
        REQUIRE(series.stamps.has_value());
        return step_of(*series.stamps, series.stamps->size - 2 * sizeof(int64_t));
    };
    auto held_at = [&](int64_t step) {
        wire::Controls held;
        REQUIRE(viewer.wait_for<wire::Controls>(&held, [&](const wire::Controls& c) {
            return caliper_test::controls_run_state(c) == CALIPER_NET_RUN_PAUSED &&
                   caliper_test::controls_run_step(c).value_or(-1) >= step;
        }));
        CHECK(caliper_test::controls_run_step(held) == step);
    };
    held_at(kPause);
    wire::Subscribe subscribe;
    subscribe.sub = 1;
    subscribe.view = "value";
    subscribe.request_id = 1;
    REQUIRE(viewer.send(subscribe));
    subscribe.sub = 2;
    subscribe.view = "picture";
    subscribe.request_id = 2;
    subscribe.max_rate = 0.001;
    REQUIRE(viewer.send(subscribe));
    uint64_t total = 0;
    for (int64_t step = kPause; step <= kPause + 2; ++step) {
        if (step > kPause) {
            wire::Control one;
            one.request_id = static_cast<uint32_t>(step);
            one.op = CALIPER_NET_OP_STEP;
            one.count = 1;
            REQUIRE(viewer.send(one));
            held_at(step);
        }
        wire::Series series;
        std::shared_ptr<const caliper_net::Bytes> raw;
        REQUIRE(viewer.wait_for<wire::Series>(&series, [&](const wire::Series& s) { return s.total > total; }, &raw));
        total = series.total;
        CHECK(newest(series) == step);
        if (step == kPause) continue;
        wire::Snapshot snapshot;
        REQUIRE(viewer.wait_for<wire::Snapshot>(&snapshot, [&](const wire::Snapshot& s) {
            return s.stamp && step_of(*s.stamp, 0) >= step;
        }, &raw));
        CHECK(step_of(*snapshot.stamp, 0) == step);
    }
}

TEST_CASE("regression: step() periodically broadcasts run.step and flushes trailing steps") {
    Run sess;
    caliper::ServeOptions so;
    so.port = 0;
    so.script = "periodic_step_report_test";
    sess.serve(so);

    // The viewer closes before the future joins its worker on assertion failure.
    std::future<int64_t> close_done;
    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(sess.stream_url()));

    wire::Controls init_ctl;
    REQUIRE(viewer.wait_for<wire::Controls>(&init_ctl));
    CHECK(caliper_test::controls_run_state(init_ctl) == CALIPER_NET_RUN_NONE);
    CHECK_FALSE(caliper_test::controls_run_step(init_ctl).has_value());

    int64_t last_step = -1;  // The first checkpoint reports step 0, before the first step.
    auto check_step = [&](const wire::Controls& ctl, int64_t target) {
        REQUIRE(caliper_test::controls_run_state(ctl) == CALIPER_NET_RUN_RUNNING);
        const auto step = caliper_test::controls_run_step(ctl);
        REQUIRE(step.has_value());
        REQUIRE(*step > last_step);
        REQUIRE(*step <= target);
        last_step = *step;
    };
    auto expect_step = [&](int64_t target) {
        while (last_step < target) {
            wire::Controls ctl;
            REQUIRE(viewer.wait_for<wire::Controls>(&ctl));
            check_step(ctl, target);
        }
    };

    // Wait for each report before the next step can replace it in the sender queue.
    for (int64_t step : {1, 2, 3}) {
        sess.step();
        expect_step(step);
    }

    // The pump can report the last step with no further step() call.
    for (int i = 0; i < 10; ++i) sess.step();
    CHECK(sess.current_step() == 13);
    expect_step(13);

    // The request resets the producer's idle timer without a Controls update.
    // Read through the next heartbeat after the reply and check for duplicate reports.
    wire::ViewRequest idle_probe;
    idle_probe.request_id = 1;
    idle_probe.sub = 1;
    idle_probe.view = "unused";
    REQUIRE(viewer.send(idle_probe));
    bool saw_probe_reply = false;
    for (;;) {
        caliper_test::ReceivedFrame frame;
        REQUIRE(viewer.wait_for_any(&frame));
        REQUIRE_FALSE(std::holds_alternative<wire::Controls>(frame.msg));
        if (const auto* reply = std::get_if<wire::ViewReply>(&frame.msg)) {
            REQUIRE(reply->request_id == idle_probe.request_id);
            REQUIRE(reply->error.is_object());
            const auto* code = reply->error.find("code");
            REQUIRE(code != nullptr);
            CHECK(code->as_string() == CALIPER_NET_ERR_UNKNOWN_SUBSCRIPTION);
            saw_probe_reply = true;
        }
        if (saw_probe_reply && std::holds_alternative<wire::Ping>(frame.msg)) break;
    }

    // Close flushes the queue before Bye while the viewer reads the final frames.
    close_done = std::async(std::launch::async, [&] {
        for (int i = 0; i < 5; ++i) sess.step();
        const auto final_step = sess.current_step();
        sess.close();
        return final_step;
    });
    for (;;) {
        caliper_test::ReceivedFrame frame;
        REQUIRE(viewer.wait_for_any(&frame));
        if (const auto* ctl = std::get_if<wire::Controls>(&frame.msg)) check_step(*ctl, 18);
        if (const auto* bye = std::get_if<wire::Bye>(&frame.msg)) {
            CHECK(bye->reason == CALIPER_NET_BYE_NORMAL);
            break;
        }
    }
    CHECK(last_step == 18);
    viewer.wait_closed();
    CHECK(close_done.get() == 18);
    const auto end = sess.last_close();
    REQUIRE(end);
    CHECK(end->connection > 0);
    REQUIRE(end->requested);
    CHECK(end->requested->code == CALIPER_NET_CLOSE_NORMAL);
    CHECK(end->requested->reason == CALIPER_NET_BYE_NORMAL);
    CHECK(end->code == CALIPER_NET_CLOSE_NORMAL);   // The close frame of the viewer.
    CHECK(end->reason.empty());
    CHECK(end->initiated_here);
    CHECK(end->sent);
    CHECK(end->unsent_bytes == 0);
}

std::optional<int> run_role(int argc, char** argv) {
    caliper_test::test_program = argv[0];
    if (argc == 4 && std::strcmp(argv[1], "--local-program") == 0) return local_program(argv[2], argv[3]);
    return std::nullopt;
}
