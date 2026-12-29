// Provides golden fixture readers for the Caliper C++ wire tests.
#pragma once
#include <doctest/doctest.h>
#include <caliper/caliper.hpp>

#include "caliper/live_net.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace wire = caliper_net::wire;
using caliper_net::Json;

namespace {

std::vector<uint8_t> read_bin(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    REQUIRE(f.good());
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

Json read_json(const fs::path& p) {
    std::ifstream f(p);
    REQUIRE(f.good());
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    Json out;
    std::string err;
    REQUIRE_MESSAGE(Json::parse(text.data(), text.size(), &out, &err, 64), err);
    return out;
}

fs::path fixtures_dir() { return fs::path(CALIPER_WIRE_FIXTURES_DIR); }

uint64_t json_u64(const Json& j, const char* key) {
    uint64_t v = 0;
    REQUIRE(j.find(key) != nullptr);
    REQUIRE(j.find(key)->get_u64(&v));
    return v;
}

template <typename T>
T read_elem(const wire::Section& s, size_t k) {
    T v{};
    std::memcpy(&v, s.data + sizeof(T) * k, sizeof(T));
    return v;
}

}  // namespace
