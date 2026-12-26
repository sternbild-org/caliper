#include "torch_support.h"
#include "test_viewer_helper.h"

TEST_CASE("from_torch zero-copy MPS tensors stream views and drive GPU confusion program") {
    if (!torch::mps::is_available()) {
        std::cout << "MPS test skipped: torch::mps::is_available() is false\n";
        return;
    }

    caliper::Session sess;
    caliper::ServeOptions serve_opts;
    serve_opts.port = 0;
    serve_opts.script = "torch_mps_test";
    serve_opts.control = true;
    serve_opts.programs = true;
    sess.serve(serve_opts);
    sess.set_pre_program_sync([]() { torch::mps::commit(); });

    // Show an MPS heatmap via lazy to_cpu staging
    auto mps_hm = torch::arange(1.0f, 17.0f, torch::TensorOptions().dtype(torch::kFloat32).device(torch::kMPS))
                      .reshape({4, 4});
    auto tv_hm = caliper::from_torch(mps_hm);
    CHECK(tv_hm.device.is_metal());
    CHECK(tv_hm.native_handle != nullptr);
    caliper::ShowOptions show_now;
    show_now.rate_hz = 0.0;
    REQUIRE(caliper::show(sess, mps_hm, "mps_hm", show_now));

    // Publish MPS logits & labels zero-copy via DLPack and execute WGSL confusion kernel
    constexpr int64_t N = 256;
    auto logits_cpu = torch::zeros({N, 10}, torch::kFloat32);
    auto labels_cpu = torch::zeros({N}, torch::kInt32);
    auto logits_acc = logits_cpu.accessor<float, 2>();
    auto labels_acc = labels_cpu.accessor<int32_t, 1>();
    std::array<float, 100> expected{};
    for (int64_t i = 0; i < N; ++i) {
        const int32_t tc = static_cast<int32_t>(i % 10);
        const int32_t pc = (i % 4 == 0) ? ((tc + 2) % 10) : tc;
        labels_acc[i] = tc;
        logits_acc[i][pc] = 4.0f;
        expected[static_cast<size_t>(tc * 10 + pc)] += 1.0f;
    }

    auto logits_mps = logits_cpu.to(torch::kMPS);
    auto labels_mps = labels_cpu.to(torch::kMPS);
    torch::mps::synchronize();

    caliper::publish(sess, "probe.logits", logits_mps);
    caliper::publish(sess, "probe.labels", labels_mps);

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(caliper::detail::control_stream_url(sess)));
    wire::Views init_views;
    REQUIRE(viewer.wait_for<wire::Views>(&init_views));

    // Install WGSL confusion program
    wire::Program p;
    p.request_id = 1;
    p.op = CALIPER_NET_PROGRAM_SET;
    p.id = "mps_confusion";
    p.wgsl = std::string(kMpsConfusionWgsl);
    p.sha256 = caliper_host::sha256_hex(p.wgsl->data(), p.wgsl->size());
    Json decl = Json::object();
    Json inputs = Json::array();
    {
        Json in0 = Json::object();
        in0.set("source", "live:probe.logits");
        in0.set("var", "logits");
        inputs.push(std::move(in0));
    }
    {
        Json in1 = Json::object();
        in1.set("source", "live:probe.labels");
        in1.set("var", "labels");
        inputs.push(std::move(in1));
    }
    decl.set("inputs", std::move(inputs));
    Json out = Json::object();
    out.set("kind", "tensor");
    Json shape = Json::array();
    shape.push(int64_t(10));
    shape.push(int64_t(10));
    out.set("shape", std::move(shape));
    decl.set("output", std::move(out));
    Json wg = Json::array();
    wg.push(int64_t(1));
    wg.push(int64_t(1));
    wg.push(int64_t(1));
    decl.set("workgroups", std::move(wg));
    Json lim = Json::object();
    lim.set("every", int64_t(1));
    decl.set("limits", std::move(lim));
    p.declaration = std::move(decl);

    REQUIRE(viewer.send(p));
    wire::ProgramState ps_ack;
    REQUIRE(viewer.wait_for<wire::ProgramState>(
        &ps_ack, [](const wire::ProgramState& ps) { return ps.request_id.value_or(0) == 1; }));

    sess.step();
    CHECK(sess.producer_loaded());

    wire::Views views2;
    REQUIRE(viewer.wait_for<wire::Views>(
        &views2, [](const wire::Views& v) { return has_view(v, "program.mps_confusion"); }));

    wire::Subscribe sub;
    sub.sub = 1;
    sub.view = "program.mps_confusion";
    sub.request_id = 2;
    REQUIRE(viewer.send(sub));

    wire::Snapshot snap;
    std::shared_ptr<const caliper_net::Bytes> raw;
    REQUIRE(viewer.wait_for<wire::Snapshot>(
        &snap, [](const wire::Snapshot& s) { return s.view == "program.mps_confusion"; }, &raw));
    CHECK(snap.data.shape == std::vector<int64_t>{10, 10});
    REQUIRE(snap.data.size == 100 * sizeof(float));
    std::array<float, 100> got{};
    std::memcpy(got.data(), snap.data.data, 100 * sizeof(float));
    for (size_t k = 0; k < 100; ++k) {
        CHECK(got[k] == doctest::Approx(expected[k]));
    }

    viewer.close();
    sess.close();
}
