// Provides shared fixtures for the Caliper C++ audio tests.
#pragma once
#include "support/scoped_env.h"
// test_cpp_audio.cpp: C++ SDK Session::audio tests covering off-by-default gate,
// Condition 3 zero device work when disabled, metadata validation, network
// capability gating, local shared memory, and optional LibTorch integration.
#ifdef CALIPER_TEST_WITH_TORCH
#  include <caliper/torch.hpp>
#  ifdef CHECK
#    undef CHECK
#  endif
#else
#  include <caliper/caliper.hpp>
#endif

#include <doctest/doctest.h>

#include "caliper/live_net.h"
#include "protocol/env_gen.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace wire = caliper_net::wire;
using caliper_net::Json;

namespace {

struct AudioEnvGuard : caliper_test::ScopedEnv {
    AudioEnvGuard() : ScopedEnv(caliper_env::kAudio, nullptr) {}
    void unset() { set(nullptr); }
};

#ifndef CALIPER_TEST_WITH_TORCH
int64_t json_i64(const Json* v) {
    int64_t out = -1;
    REQUIRE(v != nullptr);
    REQUIRE(v->get_i64(&out));
    return out;
}
#endif

}  // namespace

#ifdef CALIPER_TEST_WITH_TORCH
void check_audio_transfer(caliper::Session&, const torch::Tensor&, const torch::Tensor&);
#endif
