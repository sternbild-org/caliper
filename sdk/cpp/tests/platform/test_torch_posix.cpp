#include "torch_support.h"
#include "test_viewer_helper.h"

TEST_CASE("from_torch and tensor overloads work on CPU (contiguous, strided, typed)") {
    caliper::Session sess;
    caliper::ServeOptions serve_opts;
    serve_opts.port = 0;
    serve_opts.script = "torch_cpu_test";
    sess.serve(serve_opts);

    // Strided transposed float tensor
    auto t_base = torch::arange(1, 7, torch::kFloat32).reshape({3, 2});
    auto t_strided = t_base.t();  // shape (2, 3), non-contiguous
    CHECK_FALSE(t_strided.is_contiguous());
    caliper::ShowOptions show_now;
    show_now.rate_hz = 0.0;
    REQUIRE(caliper::show(sess, t_strided, "hm", show_now));

    // Points + scalar aux
    auto pts = torch::tensor({{0.0f, 1.0f, 2.0f}, {3.0f, 4.0f, 5.0f}}, torch::kFloat32);
    auto aux = torch::tensor({0.2f, 0.8f}, torch::kFloat32);
    caliper::PointsOptions pts_now;
    pts_now.rate_hz = 0.0;
    REQUIRE(caliper::points(sess, pts, aux, "cloud", pts_now));

    // Series from tensor + Histogram from tensor
    auto ser = torch::tensor({1.25f, 0.75f, 0.5f}, torch::kFloat32);
    REQUIRE(caliper::series(sess, ser, "curve"));
    auto hvals = torch::linspace(0.0f, 1.0f, 32);
    caliper::HistogramOptions hist_opts;
    hist_opts.bins = 8;
    hist_opts.min = 0.0;
    hist_opts.max = 1.0;
    hist_opts.rate_hz = 0.0;
    REQUIRE(caliper::histogram(sess, hvals, "dist", hist_opts));

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(sess.stream_url()));
    wire::Views views;
    REQUIRE(viewer.wait_for<wire::Views>(&views));
    CHECK(has_view(views, "hm"));
    CHECK(has_view(views, "cloud"));
    CHECK(has_view(views, "curve"));
    CHECK(has_view(views, "dist"));

    // Verify strided tensor arrived transposed accurately
    wire::Subscribe sub;
    sub.sub = 1;
    sub.view = "hm";
    sub.request_id = 1;
    REQUIRE(viewer.send(sub));

    wire::Snapshot snap;
    std::shared_ptr<const caliper_net::Bytes> raw;
    REQUIRE(viewer.wait_for<wire::Snapshot>(&snap, [](const wire::Snapshot& s) { return s.view == "hm"; }, &raw));
    CHECK(snap.data.shape == std::vector<int64_t>{2, 3});
    float got[6];
    std::memcpy(got, snap.data.data, sizeof(got));
    CHECK(got[0] == doctest::Approx(1.0f));
    CHECK(got[1] == doctest::Approx(3.0f));
    CHECK(got[2] == doctest::Approx(5.0f));
    CHECK(got[3] == doctest::Approx(2.0f));
    CHECK(got[4] == doctest::Approx(4.0f));
    CHECK(got[5] == doctest::Approx(6.0f));

    viewer.close();
    sess.close();
}


TEST_CASE("caliper::watch(model, optimizer) streams views, series, model scene, live lr control, and pause/step") {
    torch::manual_seed(42);
    TinyConvNet model;
    torch::optim::SGD optimizer(model->parameters(), torch::optim::SGDOptions(0.01));

    caliper::Session sess;
    // One-line watch on model + optimizer (starts serve() automatically on sess!)
    caliper::WatchOptions watch_opts;
    watch_opts.rate_hz = 0.0;
    watch_opts.session = &sess;
    auto handle = caliper::watch(*model, optimizer, watch_opts);
    REQUIRE(handle.active());
    REQUIRE(sess.serving());
    CHECK(handle.modules().size() == 2);

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(caliper::detail::control_stream_url(sess)));

    // Subscribe to `model` scene early to catch boxes
    wire::Views init_views;
    REQUIRE(viewer.wait_for<wire::Views>(&init_views));
    CHECK(has_view(init_views, "weights"));
    CHECK(has_view(init_views, "activations"));
    CHECK(has_view(init_views, "model"));

    // Initial CONTROLS snapshot immediately includes `lr` with max >= 2.0 (registered before serve()).
    wire::Controls init_controls;
    REQUIRE(viewer.wait_for<wire::Controls>(&init_controls));
    bool found_lr_ctrl = false;
    double lr_max = 0.0;
    for (const Json& p : init_controls.params.items()) {
        if (const Json* nm = p.find("name"); nm && nm->is_string() && nm->as_string() == "lr") {
            found_lr_ctrl = true;
            if (const Json* mx = p.find("max"); mx && mx->is_number()) lr_max = mx->as_double();
        }
    }
    CHECK(found_lr_ctrl);
    CHECK(lr_max >= 2.0);

    wire::Subscribe sub_scene;
    sub_scene.sub = 1;
    sub_scene.view = "model";
    sub_scene.request_id = 1;
    REQUIRE(viewer.send(sub_scene));
    wire::SceneUpdate init_boxes;
    REQUIRE(viewer.wait_for<wire::SceneUpdate>(
        &init_boxes, [](const wire::SceneUpdate& u) { return u.part == "boxes" && u.path == "modules"; }));
    CHECK(init_boxes.piece.find("name")->as_string() == "boxes");

    // Run 2 standard training steps (zero manual caliper calls inside loop!)
    auto x = torch::randn({4, 1, 4, 4});
    auto y = torch::tensor({0, 1, 2, 3}, torch::kLong);
    for (int s = 0; s < 2; ++s) {
        optimizer.zero_grad();
        auto logits = model->forward(x);
        auto loss = torch::nll_loss(torch::log_softmax(logits, 1), y);
        loss.backward();
        optimizer.step();
    }
    CHECK(sess.current_step() == 2);

    // Verify VIEWS now includes conv1.act, fc1.act, loss, lr, weights, model
    wire::Views live_views;
    REQUIRE(viewer.wait_for<wire::Views>(
        &live_views,
        [](const wire::Views& v) {
            return has_view(v, "conv1.act") && has_view(v, "fc1.act") && has_view(v, "loss") &&
                   has_view(v, "lr") && has_view(v, "weights") && has_view(v, "model");
        }));

    // Subscribe to `loss`, `lr`, `conv1.act`, and `weights`
    auto sub_view = [&](uint32_t sub_id, const std::string& name, uint32_t rid) {
        wire::Subscribe s;
        s.sub = sub_id;
        s.view = name;
        s.request_id = rid;
        REQUIRE(viewer.send(s));
    };
    sub_view(2, "loss", 2);
    sub_view(3, "lr", 3);
    sub_view(4, "conv1.act", 4);
    sub_view(5, "weights", 5);

    wire::Series loss_ser;
    std::shared_ptr<const caliper_net::Bytes> loss_raw;
    REQUIRE(viewer.wait_for<wire::Series>(
        &loss_ser, [](const wire::Series& s) { return s.view == "loss" && s.total >= 2; }, &loss_raw));
    CHECK(loss_ser.total == 2);

    wire::Series lr_ser;
    std::shared_ptr<const caliper_net::Bytes> lr_raw;
    REQUIRE(viewer.wait_for<wire::Series>(
        &lr_ser, [](const wire::Series& s) { return s.view == "lr" && s.total >= 2; }, &lr_raw));
    float lr_vals[2];
    std::memcpy(lr_vals, lr_ser.values.data, sizeof(lr_vals));
    CHECK(lr_vals[0] == doctest::Approx(0.01f));

    wire::Snapshot act_snap;
    std::shared_ptr<const caliper_net::Bytes> act_raw;
    REQUIRE(viewer.wait_for<wire::Snapshot>(
        &act_snap, [](const wire::Snapshot& s) { return s.view == "conv1.act"; }, &act_raw));
    CHECK(act_snap.data.shape == std::vector<int64_t>{4, 4});  // 4-D (4,4,4,4) indexed to (4,4)

    wire::Snapshot w_snap;
    std::shared_ptr<const caliper_net::Bytes> w_raw;
    REQUIRE(viewer.wait_for<wire::Snapshot>(
        &w_snap, [](const wire::Snapshot& s) { return s.view == "weights"; }, &w_raw));
    CHECK(w_snap.data.shape == std::vector<int64_t>{4, 9});  // conv1.weight (4,1,3,3) -> (4,9)

    // Live viewer CONTROL `set` on `lr` (0.5 > 0.01*10, within [start_lr/1000, max(start_lr*10, 2.0)])
    wire::Control set_lr;
    set_lr.request_id = 10;
    set_lr.op = CALIPER_NET_OP_SET;
    set_lr.name = "lr";
    set_lr.value = Json(0.5);
    REQUIRE(viewer.send(set_lr));
    wire::ControlReply lr_ack;
    REQUIRE(viewer.wait_for<wire::ControlReply>(
        &lr_ack, [](const wire::ControlReply& r) { return r.request_id == 10; }));
    CHECK(lr_ack.status == CALIPER_NET_STATUS_OK);

    // Run step 3 -> pending lr applies before optimizer.step()!
    optimizer.zero_grad();
    auto loss3 = torch::nll_loss(torch::log_softmax(model->forward(x), 1), y);
    loss3.backward();
    optimizer.step();
    CHECK(optimizer.param_groups()[0].options().get_lr() == doctest::Approx(0.5));

    wire::Series lr_ser2;
    std::shared_ptr<const caliper_net::Bytes> lr_raw2;
    REQUIRE(viewer.wait_for<wire::Series>(
        &lr_ser2, [](const wire::Series& s) { return s.view == "lr" && s.total >= 3; }, &lr_raw2));
    REQUIRE(lr_ser2.values.size >= sizeof(float));
    float last_lr = 0.0f;
    std::memcpy(&last_lr, lr_ser2.values.data + lr_ser2.values.size - sizeof(float), sizeof(float));
    CHECK(last_lr == doctest::Approx(0.5f));

    // Live viewer `pause` + `step(1)` + `resume` on training thread
    {
        std::atomic<int> bg_steps{0};
        std::atomic<bool> in_backward{false};
        std::atomic<bool> stop_bg{false};
        struct BgGuard {
            std::atomic<bool>& stop;
            caliper::Session& s;
            std::thread t;
            ~BgGuard() {
                stop.store(true);
                // Close retires queued controls and releases a paused checkpoint before the join.
                s.close();
                if (t.joinable()) t.join();
            }
        } bg{stop_bg, sess, std::thread([&]() {
                 while (!stop_bg.load()) {
                     optimizer.zero_grad();
                     auto l = torch::nll_loss(torch::log_softmax(model->forward(x), 1), y);
                     in_backward.store(true, std::memory_order_release);
                     l.backward();
                     in_backward.store(false, std::memory_order_release);
                     optimizer.step();
                     bg_steps.fetch_add(1, std::memory_order_release);
                 }
             })};

        wire::Control cp;
        cp.request_id = 20;
        cp.op = CALIPER_NET_OP_PAUSE;
        REQUIRE(viewer.send(cp));
        wire::Controls paused_c;
        REQUIRE(viewer.wait_for<wire::Controls>(
            &paused_c,
            [](const wire::Controls& c) { return caliper_test::controls_run_state(c) == CALIPER_NET_RUN_PAUSED; }));
        CHECK(sess.paused());
        CHECK(in_backward.load(std::memory_order_acquire));
        // The loss before the checkpoint is the newest data, and the learning rate of the update comes after it.
        const auto held_step = caliper_test::controls_run_step(paused_c);
        REQUIRE(held_step.has_value());
        auto newest_step = [](const wire::Series& series) {
            int64_t stamp = 0;  // The last row is the step and the time of the newest value.
            REQUIRE(series.stamps.has_value());
            REQUIRE(series.stamps->size >= 2 * sizeof(int64_t));
            std::memcpy(&stamp, series.stamps->data + series.stamps->size - 2 * sizeof(int64_t), sizeof(stamp));
            return stamp;
        };
        wire::Series held_loss;
        std::shared_ptr<const caliper_net::Bytes> held_raw;
        REQUIRE(viewer.wait_for<wire::Series>(
            &held_loss,
            [&](const wire::Series& s) {
                return s.view == "loss" && s.total == static_cast<uint64_t>(*held_step) + 1;
            },
            &held_raw));
        CHECK(newest_step(held_loss) == *held_step);
        const int frozen = bg_steps.load(std::memory_order_acquire);

        // Apply a param update while paused to deterministically confirm wait_while_paused() is active
        // without advancing bg_steps.
        wire::Control set_lr_paused;
        set_lr_paused.request_id = 201;
        set_lr_paused.op = CALIPER_NET_OP_SET;
        set_lr_paused.name = "lr";
        set_lr_paused.value = Json(0.02);
        REQUIRE(viewer.send(set_lr_paused));
        wire::ControlReply set_lr_rep;
        REQUIRE(viewer.wait_for<wire::ControlReply>(
            &set_lr_rep, [](const wire::ControlReply& r) { return r.request_id == 201; }));
        CHECK(set_lr_rep.status == CALIPER_NET_STATUS_OK);
        wire::Controls applied_c;
        REQUIRE(viewer.wait_for<wire::Controls>(
            &applied_c,
            [](const wire::Controls& c) {
                if (caliper_test::controls_run_state(c) != CALIPER_NET_RUN_PAUSED) return false;
                for (const Json& p : c.params.items()) {
                    if (p.find("name") && p.find("name")->as_string() == "lr" && p.find("pending") == nullptr &&
                        p.find("value") && std::fabs(p.find("value")->as_double() - 0.02) < 1e-6) {
                        return true;
                    }
                }
                return false;
            }));
        CHECK(bg_steps.load(std::memory_order_acquire) == frozen);

        wire::Control cs;
        cs.request_id = 21;
        cs.op = CALIPER_NET_OP_STEP;
        cs.count = 1;
        REQUIRE(viewer.send(cs));
        wire::Controls repaused;
        REQUIRE(viewer.wait_for<wire::Controls>(
            &repaused,
            [&](const wire::Controls& c) {
                return caliper_test::controls_run_state(c) == CALIPER_NET_RUN_PAUSED &&
                       caliper_test::controls_run_step(c).value_or(-1) > *held_step;
            }));
        CHECK(bg_steps.load(std::memory_order_acquire) == frozen + 1);
        CHECK(caliper_test::controls_run_step(repaused) == *held_step + 1);
        // The learning rate of the finished update has the step of the loss that this update used.
        REQUIRE(viewer.wait_for<wire::Series>(
            &held_loss,
            [&](const wire::Series& s) {
                return s.view == "lr" && s.total == static_cast<uint64_t>(*held_step) + 1;
            },
            &held_raw));
        CHECK(newest_step(held_loss) == *held_step);

        stop_bg.store(true);
        wire::Control cr;
        cr.request_id = 22;
        cr.op = CALIPER_NET_OP_RESUME;
        REQUIRE(viewer.send(cr));
    }

    handle.remove();
    CHECK_FALSE(handle.active());
    viewer.close();
    sess.close();
}

TEST_CASE("regression: caliper::watch with gradients=true skips 1-D biases, omits interventions cap, and cleans up") {
    torch::manual_seed(7);
    TinyConvNet model;
    torch::optim::SGD optimizer(model->parameters(), torch::optim::SGDOptions(0.01));

    caliper::Session sess;
    caliper::WatchOptions wopts;
    wopts.gradients = true;
    wopts.rate_hz = 0.0;
    wopts.session = &sess;
    auto handle = caliper::watch(*model, optimizer, wopts);
    REQUIRE(handle.active());

    caliper_test::TestViewer viewer;
    wire::Welcome welcome;
    REQUIRE(viewer.connect(sess.stream_url(), &welcome));
    // Must NOT advertise unimplemented interventions capability.
    CHECK(std::find(welcome.capabilities.begin(), welcome.capabilities.end(), CALIPER_NET_CAP_INTERVENTIONS) ==
          welcome.capabilities.end());

    auto x = torch::randn({4, 1, 4, 4});
    auto y = torch::tensor({0, 1, 2, 3}, torch::kLong);
    for (int s = 0; s < 2; ++s) {
        optimizer.zero_grad();
        auto logits = model->forward(x);
        auto loss = torch::nll_loss(torch::log_softmax(logits, 1), y);
        loss.backward();
        optimizer.step();
    }

    wire::Views views;
    REQUIRE(viewer.wait_for<wire::Views>(
        &views,
        [](const wire::Views& v) {
            return has_view(v, "conv1.weight.grad") && has_view(v, "fc1.weight.grad") && has_view(v, "gradients");
        }));
    // 1-D bias parameters must NOT create .grad heatmap views.
    CHECK_FALSE(has_view(views, "conv1.bias.grad"));
    CHECK_FALSE(has_view(views, "fc1.bias.grad"));

    wire::Subscribe sg;
    sg.sub = 1;
    sg.view = "conv1.weight.grad";
    sg.request_id = 1;
    REQUIRE(viewer.send(sg));
    wire::Snapshot gsnap;
    std::shared_ptr<const caliper_net::Bytes> graw;
    REQUIRE(viewer.wait_for<wire::Snapshot>(
        &gsnap, [](const wire::Snapshot& s) { return s.view == "conv1.weight.grad"; }, &graw));
    CHECK(gsnap.data.shape == std::vector<int64_t>{4, 9});
    CHECK(gsnap.data.dtype == CALIPER_NET_DTYPE_F32);

    handle.remove();
    CHECK_FALSE(handle.active());

    wire::Views after_remove;
    REQUIRE(viewer.wait_for<wire::Views>(
        &after_remove,
        [](const wire::Views& v) {
            return !has_view(v, "conv1.act") && !has_view(v, "conv1.weight.grad") && !has_view(v, "weights") &&
                   !has_view(v, "gradients") && !has_view(v, "model") && !has_view(v, "loss") && !has_view(v, "lr");
        }));

    viewer.close();
    sess.close();
}
