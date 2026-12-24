#pragma once

#include <doctest/doctest.h>

#include "protocol/net/json.h"
#include "protocol/net/wire.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <functional>
#include <thread>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace caliper_net;
using namespace caliper_net::wire;
namespace fs = std::filesystem;
namespace {

fs::path v32_dir() {
    return fs::path(CALIPER_TEST_SOURCE_ROOT) / "tests" / "support" / "fixtures" / "wire_v3" / "v3_2";
}

std::vector<uint8_t> read_bytes(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

DecodeResult decode_bytes(const std::vector<uint8_t>& b, Message* m) { return decode(b.data(), b.size(), m); }

std::vector<uint8_t> whole_segments() {   // 10 segments (k, -k) of two f32: the version of resource_split_*
    std::vector<float> v;
    for (int k = 0; k < 10; ++k) v.insert(v.end(), {float(k), float(-k)});
    std::vector<uint8_t> b(v.size() * 4);
    std::memcpy(b.data(), v.data(), b.size());
    return b;
}
}  // namespace
