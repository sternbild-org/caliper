#include "audio_support.h"
#include "test_viewer_helper.h"

void check_device_audio_off(caliper::Session& sess) {
    if (torch::mps::is_available()) {
        // Non-contiguous MPS tensor containing NaN returns false when off with zero GPU sync or host copy.
        torch::Tensor mps_nan =
            torch::full({2, 16}, std::numeric_limits<float>::quiet_NaN(),
                        torch::TensorOptions().dtype(torch::kFloat32).device(torch::kMPS))
                .transpose(0, 1);
        REQUIRE_FALSE(mps_nan.is_contiguous());
        CHECK_FALSE(caliper::audio(sess, "mps_nan_off", mps_nan, 16000));
    }
}

void check_device_audio_on(caliper::Session& sess, caliper_test::TestViewer& viewer) {
    if (torch::mps::is_available()) {
        torch::Tensor expected_mps_cpu = torch::linspace(-0.75f, 0.75f, 32, torch::kFloat32).reshape({16, 2});
        torch::Tensor mps_non_contig = expected_mps_cpu.transpose(0, 1).contiguous().to(torch::kMPS).transpose(0, 1);
        REQUIRE_FALSE(mps_non_contig.is_contiguous());
        REQUIRE(caliper::audio(sess, "mps_audio", mps_non_contig, 16000));

        wire::Views v2;
        REQUIRE(viewer.wait_for<wire::Views>(&v2, [](const wire::Views& v) { return v.views.size() == 2; }));

        wire::Subscribe sub;
        sub.request_id = 2;
        sub.sub = 2;
        sub.view = "mps_audio";
        sub.data_view = Json::object();
        REQUIRE(viewer.send(sub));
        wire::Snapshot snap;
        std::shared_ptr<const caliper_net::Bytes> keep;
        REQUIRE(viewer.wait_for<wire::Snapshot>(
            &snap, [](const wire::Snapshot& s) { return s.view == "mps_audio"; }, &keep));
        CHECK(snap.kind == CALIPER_NET_KIND_AUDIO);
        CHECK(snap.sample_rate == 16000);
        CHECK(snap.data.shape == std::vector<int64_t>{16, 2});
        REQUIRE(snap.data.size == static_cast<size_t>(expected_mps_cpu.numel()) * sizeof(float));
        CHECK(std::memcmp(snap.data.data, expected_mps_cpu.data_ptr<float>(), snap.data.size) == 0);
    }
}
