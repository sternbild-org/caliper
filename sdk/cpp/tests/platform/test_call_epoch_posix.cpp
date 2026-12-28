// The conversion callback changes the session on the caller thread. The test
// owns the samples and checks both transports after each call returns.
#include "sending_support.h"
#include "test_viewer_helper.h"
#include "support/live_viewer.h"

namespace caliper {

TEST_CASE("Series and audio discard samples when the session or view changes during conversion") {
    Session run;
    const float old_sample = -0.5f;
    const float new_sample = 0.5f;
    const auto host = TensorView::from_cpu(&old_sample, DType::F32, {1});
    auto input = host;
    input.device = Device::cuda();
    input.data = nullptr;

    SUBCASE("A new local session and a replacement offer receive no samples") {
        LocalOptions local;
        local.session = "epoch-" + std::to_string(getpid());
        local.data_dir = CALIPER_CPP_TEST_SCRATCH_DIR;
        run.open_local(local);
        run.enable_audio(true);
        input.to_cpu = [&] {
            run.close_local();
            run.open_local(local);
            return host;
        };
        CHECK_FALSE(run.series(input, "loss"));
        std::string replacement;
        input.to_cpu = [&] {
            run.offer("clip", {{"image", {"y", "x"}, {1, 1}}});
            replacement = run.data_view("clip");
            return host;
        };
        CHECK_FALSE(run.audio("clip", input, 16000));
        REQUIRE_FALSE(replacement.empty());
        CHECK(run.data_view("clip") == replacement);

        std::string why;
        const auto memory = caliper_test::read_session(local.data_dir, local.session, &why);
        REQUIRE_MESSAGE(memory, why);
        for (const char* stream : {"loss", "clip"}) {
            CAPTURE(stream);
            CHECK_FALSE(memory.entry(stream));
        }
    }

    SUBCASE("A subscriber receives only the samples from after removal") {
        ServeOptions options;
        options.audio = true;
        run.serve(options);
        input.to_cpu = [&] {
            run.remove("loss");
            REQUIRE(run.series(new_sample, "loss"));
            return host;
        };
        CHECK_FALSE(run.series(input, "loss"));
        input.to_cpu = [&] {
            run.remove("clip");
            REQUIRE(run.audio("clip", &new_sample, 1, 1, 16000));
            return host;
        };
        CHECK_FALSE(run.audio("clip", input, 16000));

        caliper_test::TestViewer viewer({CALIPER_NET_CAP_AUDIO, CALIPER_NET_CAP_TIMELINES});
        REQUIRE(viewer.connect(run.stream_url()));
        wire::Subscribe sub;
        sub.request_id = sub.sub = 1;
        sub.view = "loss";
        REQUIRE(viewer.send(sub));
        wire::Series series;
        REQUIRE(viewer.wait_for(&series));
        CHECK(series.total == 1);
        sub.request_id = sub.sub = 2;
        sub.view = "clip";
        REQUIRE(viewer.send(sub));
        wire::Snapshot clip;
        std::shared_ptr<const caliper_net::Bytes> bytes;
        REQUIRE(viewer.wait_for<wire::Snapshot>(&clip, nullptr, &bytes));
        REQUIRE(clip.data.size == sizeof(new_sample));
        CHECK(std::memcmp(clip.data.data, &new_sample, sizeof(new_sample)) == 0);
    }
}

}  // namespace caliper
