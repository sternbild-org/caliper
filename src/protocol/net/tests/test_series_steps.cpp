#include <doctest/doctest.h>

#include "protocol/net/series_steps.h"
#include "protocol/net/wire.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>

using namespace caliper_net;
using namespace caliper_net::wire;

namespace {

std::vector<uint8_t> series_frame(const char* name) {
    std::ifstream f(std::filesystem::path(CALIPER_TEST_SOURCE_ROOT) / "tests/support/fixtures/wire_v3" / name,
                    std::ios::binary);
    REQUIRE(f.good());
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

}  // namespace

TEST_CASE("net/series: steps and stamped indices round trip at the frame minor") {
    for (auto name : {"series_steps/rewind.bin", "series_steps/maximum.bin", "v3_2/series_stamps.bin", "series.bin"}) {
        CAPTURE(name);
        const auto bytes = series_frame(name);
        Message msg;
        const auto result = decode(bytes.data(), bytes.size(), &msg);
        REQUIRE(result.ok());
        const auto& series = std::get<Series>(msg);
        if (result.frame.section("steps")) {
            REQUIRE(series.steps);
            const int64_t max_step = std::numeric_limits<int64_t>::max();
            CHECK(series.replace_from == (series.total == 3 ? 5 : max_step));
            int64_t last;
            std::memcpy(&last, series.steps->data + series.steps->size - sizeof last, sizeof last);
            CHECK(last == (series.total == 3 ? 17 : max_step));
        } else {
            CHECK_FALSE(series.steps);
            CHECK_FALSE(series.replace_from);
        }
        std::vector<uint8_t> encoded;
        REQUIRE(encode(msg, &encoded, nullptr, result.frame.minor));
        CHECK(encoded == bytes);
    }
}

TEST_CASE("net/series: refuse a mismatched, negative, duplicate or decreasing step") {
    const auto bytes = series_frame("series_steps/rewind.bin");
    Message msg;
    auto result = decode(bytes.data(), bytes.size(), &msg);
    REQUIRE(result.ok());
    auto& f = result.frame;
    f.meta.erase("sections");
    f.meta.set("replace_from", 0);
    for (const std::vector<int64_t>& steps : std::vector<std::vector<int64_t>>{{9}, {-1, 9}, {9, 9}, {17, 9}}) {
        f.sections.back() = Section::make("steps", CALIPER_NET_DTYPE_I64, {(int64_t)steps.size()},
                                          steps.data(), steps.size() * sizeof(int64_t));
        std::vector<uint8_t> invalid;
        REQUIRE(encode_frame(f.type, f.meta, f.sections, &invalid));
        const auto error = decode(invalid.data(), invalid.size(), &msg);
        CHECK(error.status == DecodeResult::Status::BadMessage);
        CHECK(error.error_code == CALIPER_NET_ERR_BAD_REQUEST);
    }
}

TEST_CASE("net/series: pending cuts survive ring loss, split delivery and upstream rewinds") {
    StepHistory h;
    StepCursor viewer, relay;
    uint64_t next = 0;
    for (int64_t step : {2, 17, 9, 17}) {
        viewer.replace(step);
        relay.replace(step);
        h.append(step, {step, (float)step}, 4);
    }
    wire::Series m;
    relay.prepare(h, 0, 4, 0, true, false, true);
    relay.part(m, 4);
    CHECK(m.total == 2);
    CHECK(m.replace_from == 2);
    relay.sent(m, next);
    relay.prepare(h, next, 4, 0, true, false, true);
    relay.part(m, 4);
    CHECK(m.start == 2);
    CHECK(m.replace_from == 9);

    next = 0;
    viewer.prepare(h, next, 4, 0, true, false);
    viewer.part(m, 2);
    CHECK(m.start == 1);
    CHECK(m.total == 4);
    viewer.sent(m, next);
    CHECK(next == 0);
    for (int64_t step : {9, 12, 13, 14, 15}) {
        viewer.replace(step);
        h.append(step, {step, 0}, 4);
    }
    viewer.part(m, 2);
    CHECK(m.start == 3);
    CHECK(m.total == 4);
    CHECK(m.replace_from == 2);
    viewer.sent(m, next);
    CHECK(next == 4);
    viewer.prepare(h, next, 9, 0, true, false);
    viewer.part(m, 4);
    CHECK(m.replace_from == 9);
    CHECK(m.total == 9);
    CHECK(h.line.front().step == 12);
}
