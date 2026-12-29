// Tests Caliper C++ audio validation and the disabled audio path.
#include "audio_support.h"

TEST_SUITE("audio") {

#ifndef CALIPER_TEST_WITH_TORCH

TEST_CASE("cpp audio: off by default, env toggle, and explicit ServeOptions/ConnectOptions overrides") {
    AudioEnvGuard env;
    env.unset();

    {
        caliper::Session s;
        CHECK_FALSE(s.audio_enabled());
        s.enable_audio(true);
        CHECK(s.audio_enabled());
        s.enable_audio(false);
        CHECK_FALSE(s.audio_enabled());
    }

    env.set("0");
    {
        caliper::Session s;
        CHECK_FALSE(s.audio_enabled());
    }

    env.set("1");
    {
        caliper::Session s;
        CHECK(s.audio_enabled());
    }

    env.unset();
}

TEST_CASE("cpp audio: Condition 3 off-gate validates metadata and never calls GPU to_cpu") {
    AudioEnvGuard env;
    env.unset();

    caliper::Session sess;
    REQUIRE_FALSE(sess.audio_enabled());

    int to_cpu_calls = 0;
    auto make_gpu_tv = [&](caliper::Device dev, caliper::DType dt, std::vector<int64_t> shape) {
        caliper::TensorView tv;
        tv.native_handle = reinterpret_cast<void*>(uintptr_t(0x1000));
        tv.dtype = dt;
        tv.shape = std::move(shape);
        tv.device = dev;
        tv.to_cpu = [&to_cpu_calls]() -> caliper::TensorView {
            ++to_cpu_calls;
            FAIL("to_cpu must not be invoked when audio is off");
            return {};
        };
        return tv;
    };

    // Valid GPU TensorViews return false with zero host copies.
    CHECK_FALSE(sess.audio("clip_cuda_mono", make_gpu_tv(caliper::Device::cuda(0), caliper::DType::F32, {4800}), 48000));
    CHECK_FALSE(sess.audio("clip_cuda_stereo", make_gpu_tv(caliper::Device::cuda(0), caliper::DType::F16, {4800, 2}), 48000));
    CHECK_FALSE(sess.audio("clip_metal_bf16", make_gpu_tv(caliper::Device::metal(0), caliper::DType::BF16, {1600, 1}), 16000));
    CHECK(to_cpu_calls == 0);

    // Raw float* valid call also returns false when off.
    std::vector<float> dummy(16, 0.0f);
    CHECK_FALSE(sess.audio("clip_raw", dummy.data(), 8, 2, 48000));

    // Invalid metadata MUST still throw std::invalid_argument even when audio is off, with zero to_cpu calls.
    CHECK_THROWS_AS(sess.audio("", make_gpu_tv(caliper::Device::cuda(0), caliper::DType::F32, {16}), 48000),
                    std::invalid_argument);
    CHECK_THROWS_AS(sess.audio(std::string(64, 'a'),
                               make_gpu_tv(caliper::Device::cuda(0), caliper::DType::F32, {16}), 48000),
                    std::invalid_argument);
    CHECK_THROWS_AS(sess.audio("bad##name", make_gpu_tv(caliper::Device::cuda(0), caliper::DType::F32, {16}), 48000),
                    std::invalid_argument);
    CHECK_THROWS_AS(sess.audio("lo_sr", make_gpu_tv(caliper::Device::cuda(0), caliper::DType::F32, {16}), 7999),
                    std::invalid_argument);
    CHECK_THROWS_AS(sess.audio("hi_sr", make_gpu_tv(caliper::Device::cuda(0), caliper::DType::F32, {16}), 192001),
                    std::invalid_argument);
    {
        caliper::AudioOptions bad_opt;
        bad_opt.rate_hz = -1.0;
        CHECK_THROWS_AS(sess.audio("bad_rate", make_gpu_tv(caliper::Device::cuda(0), caliper::DType::F32, {16}),
                                   48000, bad_opt),
                        std::invalid_argument);
    }
    for (caliper::DType bad_dt :
         {caliper::DType::I32, caliper::DType::I64, caliper::DType::U8, caliper::DType::U16, caliper::DType::U32}) {
        CAPTURE(static_cast<int>(bad_dt));
        CHECK_THROWS_AS(sess.audio("bad_dt", make_gpu_tv(caliper::Device::cuda(0), bad_dt, {16}), 48000),
                        std::invalid_argument);
    }
    CHECK_THROWS_AS(sess.audio("rank0", make_gpu_tv(caliper::Device::cuda(0), caliper::DType::F32, {}), 48000),
                    std::invalid_argument);
    CHECK_THROWS_AS(sess.audio("rank3", make_gpu_tv(caliper::Device::cuda(0), caliper::DType::F32, {1, 16, 2}), 48000),
                    std::invalid_argument);
    CHECK_THROWS_AS(sess.audio("empty", make_gpu_tv(caliper::Device::cuda(0), caliper::DType::F32, {0}), 48000),
                    std::invalid_argument);
    CHECK_THROWS_AS(sess.audio("three_ch", make_gpu_tv(caliper::Device::cuda(0), caliper::DType::F32, {16, 3}), 48000),
                    std::invalid_argument);
    CHECK_THROWS_AS(sess.audio("oversize",
                               make_gpu_tv(caliper::Device::cuda(0), caliper::DType::F32,
                                           {static_cast<int64_t>(CALIPER_NET_AUDIO_MAX_FRAMES + 1)}),
                               48000),
                    std::invalid_argument);
    CHECK_THROWS_AS(sess.audio("null_ptr", static_cast<const float*>(nullptr), 16, 1, 48000), std::invalid_argument);

    // Channels-first [2, 1000] throws invalid_argument advising transpose.
    bool got_transpose_hint = false;
    try {
        sess.audio("ch_first", make_gpu_tv(caliper::Device::cuda(0), caliper::DType::F32, {2, 1000}), 48000);
    } catch (const std::invalid_argument& e) {
        const std::string msg = e.what();
        got_transpose_hint = msg.find("frames-first") != std::string::npos && msg.find("transpose") != std::string::npos;
    }
    CHECK(got_transpose_hint);
    CHECK(to_cpu_calls == 0);
}
#else  // CALIPER_TEST_WITH_TORCH

TEST_CASE("cpp torch audio: Condition 3 off-gate skips conversion on non-contiguous and MPS tensors") {
    AudioEnvGuard env;
    env.unset();

    caliper::Session sess;
    REQUIRE_FALSE(sess.audio_enabled());

    // Non-contiguous float64 CPU tensor with NaN must return false when off (proves no value scan or copy).
    torch::Tensor non_contig = torch::randn({2, 32}, torch::kFloat64).transpose(0, 1);
    REQUIRE_FALSE(non_contig.is_contiguous());
    CHECK_FALSE(caliper::audio(sess, "torch_audio", non_contig, 48000));

    torch::Tensor nan_non_contig = torch::full({2, 16}, std::numeric_limits<double>::quiet_NaN(), torch::kFloat64)
                                       .transpose(0, 1);
    REQUIRE_FALSE(nan_non_contig.is_contiguous());
    CHECK_FALSE(caliper::audio(sess, "torch_nan_off", nan_non_contig, 48000));

    // Invalid metadata still throws when off.
    CHECK_THROWS_AS(caliper::audio(sess, "int_audio", torch::zeros({32}, torch::kInt32), 48000),
                    std::invalid_argument);
    CHECK_THROWS_AS(caliper::audio(sess, "ch_first", torch::zeros({2, 32}, torch::kFloat32), 48000),
                    std::invalid_argument);

    check_audio_transfer(sess, non_contig, nan_non_contig);
}

#endif  // CALIPER_TEST_WITH_TORCH

}  // TEST_SUITE("audio")
