#include "stream_linux.h"

TEST_CASE("CUDA views copy on the caller thread unless a supported local session writes the slot") {
    if (!torch::cuda::is_available() || caliper_test::force_no_gpu() ||
        !caliper::detail::CaptureCheck<c10::Stream>::available)
        CALIPER_SKIP_NO_GPU("CUDA LibTorch with stream capture queries is unavailable");

    caliper::Session session;
    session.serve();
    auto trace = std::make_shared<Observation>();
    auto xy = torch::arange(1, 5, torch::TensorOptions().device(torch::kCUDA).dtype(torch::kFloat)).view({2, 2});
    auto labels = torch::arange(2, torch::TensorOptions().device(torch::kCUDA).dtype(torch::kLong));
    caliper::PointsOptions opts;
    opts.classes = 2;
    opts.rate_hz = 0;
    auto emit = [&] {
        return session.points(observe(xy, trace), caliper::from_torch(labels), "embedding", opts);
    };
    // A network-only session copies on the caller thread. No slot writer,
    // worker or event fence takes part.
    REQUIRE(emit());
    CHECK(trace->host_reads.load() == 1);
    CHECK(trace->begins.load() == 0);
    xy.add_(10);
    labels.fill_(1);

    auto hist = std::make_shared<Observation>();
    caliper::HistogramOptions bins;
    bins.bins = 4;
    REQUIRE(session.histogram(observe(torch::arange(4, xy.options()), hist), "hist", bins));
    CHECK(hist->host_reads.load() == 1);
    CHECK(hist->begins.load() == 0);
    auto heat = std::make_shared<Observation>();
    caliper::ShowOptions plain;
    plain.rate_hz = 0;
    REQUIRE(session.show(observe(torch::ones({2, 2}, xy.options()), heat), "heat", plain));
    CHECK(heat->host_reads.load() == 1);
    CHECK(heat->begins.load() == 0);

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(session.stream_url()));
    CHECK_FALSE(session.local_attached());
    wire::Views views;
    REQUIRE(viewer.wait_for<wire::Views>(&views));
    REQUIRE(has_view(views, "embedding"));
    wire::Subscribe sub;
    sub.request_id = sub.sub = 1;
    sub.view = "embedding";
    REQUIRE(viewer.send(sub));
    wire::ViewReply reply;
    REQUIRE(viewer.wait_for<wire::ViewReply>(&reply));
    REQUIRE(reply.error.is_null());
    REQUIRE(reply.sub == 1);
    REQUIRE(reply.view == sub.view);

    auto check = [&](const std::vector<float>& coords, const std::vector<float>& expected_labels) {
        wire::Snapshot snap;
        std::shared_ptr<const caliper_net::Bytes> raw;
        REQUIRE(viewer.wait_for<wire::Snapshot>(&snap, [](const auto& s) { return s.sub == 1; }, &raw));
        REQUIRE(snap.data.shape == std::vector<int64_t>{2, 2});
        REQUIRE(snap.aux.has_value());
        REQUIRE(snap.aux->shape == std::vector<int64_t>{2});
        CHECK(std::memcmp(snap.data.data, coords.data(), coords.size() * sizeof(float)) == 0);
        CHECK(std::memcmp(snap.aux->data, expected_labels.data(), expected_labels.size() * sizeof(float)) == 0);
    };
    // The late subscription receives the host copy of the call.
    check({1, 2, 3, 4}, {0, 1});
    CHECK(trace->host_reads.load() == 1);

    // Token-only sessions cannot admit a CUDA reader, so they keep the host route.
    caliper::LocalOptions local;
    local.write_session_file = false;
    session.open_local(local);
    REQUIRE(emit());
    CHECK(trace->host_reads.load() == 2);
    CHECK(trace->begins.load() == 0);
    CHECK(trace->addresses[0] == 0);
    check({11, 12, 13, 14}, {1, 1});
    if (auto folder = mapped_slot_folder(xy.get_device()); !folder.empty()) {
        local.write_session_file = true;
        local.data_dir = std::move(folder);
        session.open_local(local);
        REQUIRE(emit());
        CHECK(trace->begins.load() == 1);
        for (auto address : trace->addresses) CHECK(address != 0);
        // Only the active subscription reads host data, after the event.
        check({11, 12, 13, 14}, {1, 1});
        CHECK(trace->host_reads.load() == 4);

        // A generic CUDA label view stages through its own host callback.
        int label_reads = 0;
        const std::vector<float> host_labels = {1, 0};
        caliper::TensorView generic;
        generic.device = caliper::Device::cuda(xy.get_device());
        generic.shape = {2};
        generic.to_cpu = [&] {
            ++label_reads;
            return caliper::TensorView::from_vector(host_labels);
        };
        REQUIRE(session.points(observe(xy, trace), generic, "embedding", opts));
        CHECK(label_reads == 1);
        CHECK(trace->begins.load() == 2);
        check({11, 12, 13, 14}, {1, 0});

        // An image takes the host transform, so it keeps the host route.
        auto image = std::make_shared<Observation>();
        auto rgb = torch::zeros({4, 4, 3}, xy.options().dtype(torch::kUInt8));
        REQUIRE(session.show(observe(rgb, image), "image", plain));
        CHECK(image->host_reads.load() == 1);
        CHECK(image->begins.load() == 0);
    }
    viewer.close();
}
