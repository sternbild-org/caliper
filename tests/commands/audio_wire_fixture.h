#pragma once
#include <doctest/doctest.h>

#include "compute/live/audio_gate.h"
#include "caliper/live_net.h"
#include "protocol/env_gen.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"
#include "protocol/net/ws.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace wire = caliper_net::wire;
using caliper_net::Bytes;
using caliper_net::Json;

namespace {

Json make_audio_view_entry(uint64_t id, const std::string& name, int64_t frames, int64_t channels,
                           int64_t sample_rate) {
    Json d = Json::object();
    d.set("id", id);
    d.set("name", name);
    d.set("kind", int64_t(CALIPER_NET_KIND_AUDIO));
    d.set("sample_rate", sample_rate);
    Json dims = Json::array();
    Json df = Json::object();
    df.set("name", "frame");
    df.set("size", frames);
    dims.push(std::move(df));
    Json dc = Json::object();
    dc.set("name", "channel");
    dc.set("size", channels);
    dims.push(std::move(dc));
    Json src = Json::object();
    src.set("name", "samples");
    src.set("dtype", "f32");
    src.set("dims", std::move(dims));
    Json srcs = Json::array();
    srcs.push(std::move(src));
    d.set("sources", std::move(srcs));
    d.set("default", Json::object());
    return d;
}

}  // namespace
namespace {
int64_t json_i64(const Json* v) {
    int64_t out = -1;
    REQUIRE(v != nullptr);
    REQUIRE(v->get_i64(&out));
    return out;
}

}  // namespace
