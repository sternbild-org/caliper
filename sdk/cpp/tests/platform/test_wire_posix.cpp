#include "wire_support.h"
#include "sending_support.h"
#include "test_viewer_helper.h"

namespace {

using Run = caliper::Session;

void check_emitted_against_golden(const std::shared_ptr<const caliper_net::Bytes>& raw,
                                  const fs::path& golden_json_rel,
                                  const std::vector<std::string>& required_meta_keys,
                                  const std::vector<std::string>& expected_section_names) {
    REQUIRE(raw != nullptr);
    REQUIRE_FALSE(raw->empty());
    const Json golden = read_json(fixtures_dir() / golden_json_rel);
    const Json* ghdr = golden.find("header");
    const Json* gmeta = golden.find("meta");
    const Json* gsecs = golden.find("sections");
    REQUIRE(ghdr != nullptr);
    REQUIRE(gmeta != nullptr);
    REQUIRE(gsecs != nullptr);

    wire::Frame f;
    wire::FrameError fe;
    INFO("golden=" << golden_json_rel.string());
    REQUIRE_MESSAGE(wire::decode_frame(raw->data(), raw->size(), &f, &fe), fe.reason << ": " << fe.message);
    CHECK(f.type == json_u64(*ghdr, "type"));
    CHECK(f.major == CALIPER_NET_PROTOCOL_MAJOR);
    CHECK(f.minor == CALIPER_NET_PROTOCOL_MINOR);
    CHECK(f.meta.is_object());

    for (const std::string& key : required_meta_keys) {
        INFO("key=" << key << " golden=" << golden_json_rel.string());
        const Json* gv = gmeta->find(key);
        const Json* fv = f.meta.find(key);
        REQUIRE(gv != nullptr);
        REQUIRE(fv != nullptr);
        CHECK(fv->is_object() == gv->is_object());
        CHECK(fv->is_array() == gv->is_array());
        CHECK(fv->is_string() == gv->is_string());
        CHECK(fv->is_bool() == gv->is_bool());
        CHECK(fv->is_number() == gv->is_number());
    }

    REQUIRE(f.sections.size() == expected_section_names.size());
    for (size_t i = 0; i < expected_section_names.size(); ++i) {
        CHECK(f.sections[i].name == expected_section_names[i]);
        CHECK(f.sections[i].offset % 8 == 0);
        // Check section dtype matches the golden fixture's section of the same name.
        bool matched_golden = false;
        for (const Json& gs : gsecs->items()) {
            if (gs.find("name") && gs.find("name")->as_string() == expected_section_names[i]) {
                CHECK(f.sections[i].dtype == static_cast<int64_t>(json_u64(gs, "dtype")));
                matched_golden = true;
                break;
            }
        }
        CHECK(matched_golden);
    }

    wire::Message msg;
    const wire::DecodeResult dr = wire::decode(raw->data(), raw->size(), &msg);
    REQUIRE_MESSAGE(dr.ok(), dr.error_code << ": " << dr.message);
    CHECK(wire::message_type(msg) == f.type);

    std::vector<uint8_t> reenc;
    std::string err;
    REQUIRE_MESSAGE(wire::encode(msg, &reenc, &err, f.minor), err);
    CHECK(reenc == *raw);
}
}  // namespace
TEST_CASE("Caliper::Caliper emits wire-valid VIEWS, SNAPSHOT, SERIES, CONTROLS, SELECTION, and 3.2 piece SCENE frames") {
    Run sess;
    caliper::ServeOptions so;
    so.port = 0;
    so.script = "wire_test";
    so.control_token = "control-token-of-the-wire-test";
    sess.serve(so);
    REQUIRE(sess.serving());

    // Pre-populate views, controls, item space, and scene before viewer connects.
    std::vector<float> mat = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
    sess.show(caliper::TensorView::from_vector(mat, {2, 3}), "grid");
    sess.series(0.5, "loss");
    sess.series(0.25, "loss");
    caliper::ParamOptions lr_opts;
    lr_opts.min = 0.0001;
    lr_opts.max = 1.0;
    lr_opts.log = true;
    auto p_lr = sess.param("lr", 0.01, lr_opts);
    auto act = sess.action("snap", []() { return std::string("ok"); });
    auto sp = sess.items("samples");
    sp.select({1, 3, 5});

    auto sc = sess.scene("world", true);
    std::vector<float> centers = {0.0f, 0.0f, 0.0f, 1.0f, 2.0f, 3.0f};
    std::vector<float> halves = {0.5f, 0.5f, 0.5f, 0.25f, 0.25f, 0.25f};
    caliper::SceneBoxesOptions box_opts;
    box_opts.fill = true;
    box_opts.rate_hz = 0.0;
    sc.boxes("boxes", caliper::TensorView::from_vector(centers, {2, 3}),
             caliper::TensorView::from_vector(halves, {2, 3}), box_opts);
    sc.classes({{0, "bg", std::array<uint8_t, 4>{10, 20, 30, 255}}, {1, "fg", std::nullopt}});
    std::array<float, 16> id_mat = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1};
    sc.transform("boxes", id_mat);

    caliper_test::TestViewer viewer;
    wire::Welcome welcome;
    // This viewer also sends CONTROL, which the public link of the session does not allow.
    REQUIRE(viewer.connect("ws://127.0.0.1:" + std::to_string(sess.port()) + CALIPER_NET_PATH "?" CALIPER_NET_TOKEN_PARAM "=" + so.control_token,
                           &welcome));
    CHECK(welcome.role == CALIPER_NET_ROLE_PRODUCER);

    wire::Views views;
    std::shared_ptr<const caliper_net::Bytes> views_raw;
    REQUIRE(viewer.wait_for<wire::Views>(&views, nullptr, &views_raw));
    CHECK(views.list.size() == 3);  // grid, loss, world
    check_emitted_against_golden(views_raw, "views.json", {"views"}, {});

    wire::Controls controls;
    std::shared_ptr<const caliper_net::Bytes> controls_raw;
    REQUIRE(viewer.wait_for<wire::Controls>(&controls, nullptr, &controls_raw));
    CHECK(controls.params.size() == 1);
    CHECK(controls.actions.size() == 1);
    check_emitted_against_golden(controls_raw, fs::path("v3_1") / "controls.json", {"run", "params", "actions"}, {});

    wire::Selection sel;
    std::shared_ptr<const caliper_net::Bytes> sel_raw;
    REQUIRE(viewer.wait_for<wire::Selection>(&sel, nullptr, &sel_raw));
    CHECK(sel.space == "samples");
    CHECK(caliper_test::json_i64_vec(sel.items) == std::vector<int64_t>{1, 3, 5});
    check_emitted_against_golden(sel_raw, fs::path("v3_1") / "selection.json", {"space", "items"}, {});

    // Subscribe to heatmap `grid`
    wire::Subscribe sub_grid;
    sub_grid.sub = 1;
    sub_grid.view = "grid";
    sub_grid.request_id = 10;
    REQUIRE(viewer.send(sub_grid));

    wire::ViewReply vr_grid;
    REQUIRE(viewer.wait_for<wire::ViewReply>(&vr_grid, [](const wire::ViewReply& r) { return r.request_id == 10; }));
    CHECK(vr_grid.error.is_null());

    wire::Snapshot snap;
    std::shared_ptr<const caliper_net::Bytes> snap_raw;
    REQUIRE(viewer.wait_for<wire::Snapshot>(&snap, [](const wire::Snapshot& s) { return s.view == "grid"; },
                                            &snap_raw));
    check_emitted_against_golden(snap_raw, fs::path("v3_2") / "snapshot_stamped.json",
                                 {"sub", "view", "seq", "stamp_ns", "kind", "colormap", "flags", "vmin", "vmax",
                                  "stats", "sections"},
                                 {"data", "stamp"});
    CHECK(snap.data.shape == std::vector<int64_t>{2, 3});
    REQUIRE(snap.data.size == 6 * sizeof(float));
    float vals[6];
    std::memcpy(vals, snap.data.data, sizeof(vals));
    CHECK(vals[0] == doctest::Approx(1.0f));
    CHECK(vals[5] == doctest::Approx(6.0f));

    // Subscribe to series `loss`
    wire::Subscribe sub_loss;
    sub_loss.sub = 2;
    sub_loss.view = "loss";
    sub_loss.request_id = 11;
    REQUIRE(viewer.send(sub_loss));

    wire::Series ser;
    std::shared_ptr<const caliper_net::Bytes> ser_raw;
    REQUIRE(viewer.wait_for<wire::Series>(&ser, [](const wire::Series& s) { return s.view == "loss"; },
                                          &ser_raw));
    check_emitted_against_golden(ser_raw, fs::path("v3_2") / "series_stamps.json",
                                 {"sub", "view", "start", "total", "stamp_ns", "sections"},
                                 {"values", "stamps"});
    CHECK(ser.total == 2);
    REQUIRE(ser.values.size == 2 * sizeof(float));
    float svals[2];
    std::memcpy(svals, ser.values.data, sizeof(svals));
    CHECK(svals[0] == doctest::Approx(0.5f));
    CHECK(svals[1] == doctest::Approx(0.25f));

    // Subscribe to scene `world` and verify RESOURCE + piece-form SCENE_UPDATE + CLASSES + TRANSFORMS
    wire::Subscribe sub_scene;
    sub_scene.sub = 3;
    sub_scene.view = "world";
    sub_scene.request_id = 12;
    REQUIRE(viewer.send(sub_scene));

    wire::SceneClear sc_reset;
    std::shared_ptr<const caliper_net::Bytes> sc_reset_raw;
    REQUIRE(viewer.wait_for<wire::SceneClear>(
        &sc_reset, [](const wire::SceneClear& c) { return c.reset; }, &sc_reset_raw));
    check_emitted_against_golden(sc_reset_raw, fs::path("v3_2") / "scene_clear_reset.json",
                                 {"sub", "view", "seq", "stamp_ns", "path", "reset", "state"}, {});

    wire::SceneClasses sc_cls;
    std::shared_ptr<const caliper_net::Bytes> sc_cls_raw;
    REQUIRE(viewer.wait_for<wire::SceneClasses>(&sc_cls, nullptr, &sc_cls_raw));
    check_emitted_against_golden(sc_cls_raw, fs::path("v3_2") / "scene_classes.json",
                                 {"sub", "view", "seq", "stamp_ns", "classes"}, {});

    wire::SceneTransforms sc_tr;
    std::shared_ptr<const caliper_net::Bytes> sc_tr_raw;
    REQUIRE(viewer.wait_for<wire::SceneTransforms>(&sc_tr, nullptr, &sc_tr_raw));
    CHECK(sc_tr.paths == std::vector<std::string>{"boxes"});
    check_emitted_against_golden(sc_tr_raw, fs::path("v3_2") / "scene_transforms_static.json",
                                 {"sub", "view", "seq", "stamp_ns", "paths", "sections"}, {"matrices"});

    wire::Resource res_boxes;
    std::shared_ptr<const caliper_net::Bytes> res_raw;
    REQUIRE(viewer.wait_for<wire::Resource>(&res_boxes, [](const wire::Resource& r) { return r.resource == "boxes"; }, &res_raw));
    check_emitted_against_golden(res_raw, fs::path("v3_2") / "resource_scene_boxes_bundle_boxes.json",
                                 {"program", "resource", "step", "count", "stride", "sections"}, {"resource"});
    CHECK(res_boxes.count == 2);
    CHECK(res_boxes.stride == 64);
    CHECK(wire::scene_program_id(res_boxes.program));

    wire::SceneUpdate sc_upd;
    std::shared_ptr<const caliper_net::Bytes> sc_upd_raw;
    REQUIRE(viewer.wait_for<wire::SceneUpdate>(
        &sc_upd, [](const wire::SceneUpdate& u) { return u.part == "boxes"; }, &sc_upd_raw));
    check_emitted_against_golden(sc_upd_raw, fs::path("v3_2") / "scene_update_boxes_bundle.json",
                                 {"sub", "view", "seq", "stamp_ns", "path", "part", "program", "piece", "resources",
                                  "arrays"},
                                 {});
    REQUIRE(sc_upd.program.has_value());
    CHECK(*sc_upd.program == res_boxes.program);
    CHECK(sc_upd.piece.find("name")->as_string() == "boxes");
    CHECK(sc_upd.arrays.empty());
    CHECK(sc_upd.names == std::vector<std::string>{"centers", "half_sizes"});

    // Send CONTROL set and verify CONTROL_REPLY
    wire::Control ctl_set;
    ctl_set.request_id = 20;
    ctl_set.op = CALIPER_NET_OP_SET;
    ctl_set.name = "lr";
    ctl_set.value = Json(0.05);
    REQUIRE(viewer.send(ctl_set));

    wire::ControlReply ctl_rep;
    std::shared_ptr<const caliper_net::Bytes> ctl_rep_raw;
    REQUIRE(viewer.wait_for<wire::ControlReply>(
        &ctl_rep, [](const wire::ControlReply& r) { return r.request_id == 20; }, &ctl_rep_raw));
    check_emitted_against_golden(ctl_rep_raw, fs::path("v3_1") / "control_reply_set.json",
                                 {"request_id", "op", "status", "name", "value"}, {});
    CHECK(ctl_rep.status == CALIPER_NET_STATUS_OK);
    CHECK(p_lr.value() == doctest::Approx(0.05));

    viewer.close();
    sess.close();
}

TEST_CASE("wire golden fixtures: PROGRAM_STATE reports the piece count refusals of Caliper Py") {
    // _programs_pieces.py declares the messages. The wire accepts the manifest before the sender checks its counts.
    const auto bytes = read_bin(fixtures_dir() / "v3_2/program_set_piece.bin");
    wire::Message msg;
    REQUIRE(wire::decode(bytes.data(), bytes.size(), &msg).ok());
    auto& program = std::get<wire::Program>(msg);
    const Json cases = read_json(fixtures_dir().parent_path() / "piece_counts.json");
    REQUIRE(cases.has("inputs"));
    REQUIRE(cases.has("resources"));
    Run run;
    run.serve();
    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(caliper::detail::control_stream_url(run)));
    for (const auto& [field, expected] : cases.members()) {
        INFO(field);
        const auto count = json_u64(expected, "count");
        const auto limit = field == "inputs" ? CALIPER_NET_PROGRAM_MAX_INPUTS : CALIPER_NET_MAX_RESOURCES;
        REQUIRE(count == limit + 1);
        Json entries = Json::array();
        for (size_t i = 0; i < count; ++i) entries.push(Json::object());
        program.manifest = Json::object();
        program.manifest.set(field, std::move(entries));
        REQUIRE(viewer.send(program));
        caliper_test::ReceivedFrame frame;
        const wire::ProgramState* reply;
        do {
            REQUIRE(viewer.wait_for_any(&frame));
            if (const auto* failure = std::get_if<wire::Error>(&frame.msg)) FAIL(failure->message);
            reply = std::get_if<wire::ProgramState>(&frame.msg);
        } while (!reply || !reply->request_id);
        REQUIRE(reply->request_id == program.request_id);
        REQUIRE(reply->programs.size() == 1);
        const Json* error = reply->programs.at(0).find("error");
        REQUIRE(error != nullptr);
        for (const auto* key : {"code", "message"}) {
            REQUIRE(error->has(key));
            REQUIRE(expected.has(key));
            CHECK(error->find(key)->as_string() == expected.find(key)->as_string());
        }
    }
}

TEST_CASE("a connection holds 256 subscriptions, and each connection has its own count") {
    Run run;
    caliper::ServeOptions so;
    so.port = 0;
    so.script = "subscription_count";
    so.token = "token-of-the-subscription-count";
    run.serve(so);
    REQUIRE(run.serving());
    run.series(0.5, "loss");
    const std::string url =
        "ws://127.0.0.1:" + std::to_string(run.port()) + CALIPER_NET_PATH "?" CALIPER_NET_TOKEN_PARAM "=" + so.token;

    uint32_t request = 0;
    const auto subscribe = [&](caliper_test::TestViewer& viewer, uint32_t sub) {
        wire::Subscribe m;
        m.sub = sub;
        m.view = "loss";
        m.request_id = ++request;
        REQUIRE(viewer.send(m));
        wire::ViewReply reply;
        REQUIRE(viewer.wait_for<wire::ViewReply>(&reply, [&](const wire::ViewReply& r) { return r.request_id == request; }));
        CHECK(reply.sub == sub);
        return reply.error;
    };

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(url));
    constexpr uint32_t limit = CALIPER_NET_MAX_SUBSCRIPTIONS;
    for (uint32_t sub = 1; sub <= limit; ++sub) REQUIRE(subscribe(viewer, sub).is_null());
    const Json refused = subscribe(viewer, limit + 1);
    REQUIRE(refused.is_object());
    CHECK(refused.find("code")->as_string() == CALIPER_NET_ERR_LIMIT);
    CHECK(refused.find("message")->as_string() == "at most 256 subscriptions per connection");

    // A SUBSCRIBE of a sub that is open replaces that subscription. An UNSUBSCRIBE leaves room for a new one.
    CHECK(subscribe(viewer, limit).is_null());
    REQUIRE(viewer.send(wire::Unsubscribe{1}));
    CHECK(subscribe(viewer, limit + 1).is_null());
    CHECK(subscribe(viewer, 1).is_object());

    caliper_test::TestViewer second;
    REQUIRE(second.connect(url));
    CHECK(subscribe(second, 1).is_null());
}
