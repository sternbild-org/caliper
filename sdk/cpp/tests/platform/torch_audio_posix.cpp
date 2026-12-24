#include "audio_support.h"
#include "test_viewer_helper.h"

void check_device_audio_off(caliper::Session&);
void check_device_audio_on(caliper::Session&, caliper_test::TestViewer&);

void check_audio_transfer(caliper::Session& sess, const torch::Tensor& non_contig, const torch::Tensor& nan_non_contig) {
    check_device_audio_off(sess);

    // Enabled accepts non-contiguous float64 CPU tensor, rejects NaN, and streams bit-exact PCM.
    caliper::ServeOptions so;
    so.port = 0;
    so.audio = true;
    sess.serve(so);
    REQUIRE(sess.serving());
    REQUIRE(sess.audio_enabled());

    CHECK_THROWS_AS(caliper::audio(sess, "torch_nan_on", nan_non_contig, 48000), std::invalid_argument);
    REQUIRE(caliper::audio(sess, "torch_audio", non_contig, 48000));

    caliper_test::TestViewer viewer({CALIPER_NET_CAP_AUDIO, CALIPER_NET_CAP_TIMELINES});
    REQUIRE(viewer.connect(sess.stream_url()));
    wire::Views views;
    REQUIRE(viewer.wait_for<wire::Views>(&views, [](const wire::Views& v) { return v.views.size() >= 1; }));

    {
        wire::Subscribe sub;
        sub.request_id = 1;
        sub.sub = 1;
        sub.view = "torch_audio";
        sub.data_view = Json::object();
        REQUIRE(viewer.send(sub));
        wire::Snapshot snap;
        std::shared_ptr<const caliper_net::Bytes> keep;
        REQUIRE(viewer.wait_for<wire::Snapshot>(
            &snap, [](const wire::Snapshot& s) { return s.view == "torch_audio"; }, &keep));
        CHECK(snap.kind == CALIPER_NET_KIND_AUDIO);
        CHECK(snap.sample_rate == 48000);
        CHECK(snap.data.shape == std::vector<int64_t>{32, 2});
        torch::Tensor expected_cpu = non_contig.to(torch::kFloat32).contiguous();
        REQUIRE(snap.data.size == static_cast<size_t>(expected_cpu.numel()) * sizeof(float));
        CHECK(std::memcmp(snap.data.data, expected_cpu.data_ptr<float>(), snap.data.size) == 0);
    }

    check_device_audio_on(sess, viewer);

    viewer.close();
    sess.close();
}
