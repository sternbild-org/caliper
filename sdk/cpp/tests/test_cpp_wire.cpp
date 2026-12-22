// test_cpp_wire.cpp: golden wire v3 / v3.1 / v3.2 / invalid fixture tests and
// round-trip wire decoding tests for every frame emitted by Caliper::Caliper.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "wire_support.h"
#include "../../../tests/support/test_notice.h"

TEST_CASE("wire golden fixtures: v3, v3_1, and v3_2 match metadata, sections, and canonical bytes") {
    const std::vector<fs::path> dirs = {
        fixtures_dir(),
        fixtures_dir() / "v3_1",
        fixtures_dir() / "v3_2",
    };
    size_t checked = 0;
    for (const auto& dir : dirs) {
        REQUIRE(fs::is_directory(dir));
        std::vector<fs::path> bins;
        for (const auto& entry : fs::directory_iterator(dir)) {
            if (entry.is_regular_file() && entry.path().extension() == ".bin") {
                bins.push_back(entry.path());
            }
        }
        std::sort(bins.begin(), bins.end());
        for (const fs::path& bin_path : bins) {
            const std::string stem = bin_path.stem().string();
            const fs::path json_path = bin_path.parent_path() / (stem + ".json");
            if (!fs::exists(json_path)) continue;

            const auto bytes = read_bin(bin_path);
            const Json expected = read_json(json_path);

            wire::Frame f;
            wire::FrameError fe;
            INFO("fixture: " << bin_path.string());
            REQUIRE_MESSAGE(wire::decode_frame(bytes.data(), bytes.size(), &f, &fe),
                            fe.reason << ": " << fe.message);

            const Json* hdr = expected.find("header");
            REQUIRE(hdr != nullptr);
            CHECK(f.type == json_u64(*hdr, "type"));
            CHECK(f.major == json_u64(*hdr, "major"));
            CHECK(f.minor == json_u64(*hdr, "minor"));
            CHECK(f.flags == json_u64(*hdr, "flags"));
            CHECK(bytes.size() == json_u64(*hdr, "frame_len"));
            REQUIRE(expected.find("meta") != nullptr);
            CHECK(*expected.find("meta") == f.meta);

            const Json* secs = expected.find("sections");
            REQUIRE(secs != nullptr);
            REQUIRE(f.sections.size() == secs->size());
            for (size_t i = 0; i < f.sections.size(); ++i) {
                const wire::Section& s = f.sections[i];
                const Json& d = secs->at(i);
                CHECK(s.name == d.find("name")->as_string());
                CHECK(s.dtype == static_cast<int64_t>(json_u64(d, "dtype")));
                CHECK(s.offset == json_u64(d, "offset"));
                CHECK(s.size == json_u64(d, "length"));
                CHECK(s.offset % 8 == 0);
                const Json& shape = *d.find("shape");
                REQUIRE(s.shape.size() == shape.size());
                for (size_t k = 0; k < shape.size(); ++k) {
                    int64_t dim = 0;
                    REQUIRE(shape.at(k).get_i64(&dim));
                    CHECK(s.shape[k] == dim);
                }
                const Json& vals = *d.find("values");
                REQUIRE(static_cast<int64_t>(vals.size()) == s.count());
                for (size_t k = 0; k < vals.size(); ++k) {
                    if (s.dtype == CALIPER_NET_DTYPE_F32) {
                        CHECK(read_elem<float>(s, k) == static_cast<float>(vals.at(k).as_double()));
                    } else if (s.dtype == CALIPER_NET_DTYPE_U8) {
                        CHECK(read_elem<uint8_t>(s, k) == static_cast<uint8_t>(vals.at(k).as_double()));
                    } else if (s.dtype == CALIPER_NET_DTYPE_I32) {
                        CHECK(read_elem<int32_t>(s, k) == static_cast<int32_t>(vals.at(k).as_double()));
                    } else if (s.dtype == CALIPER_NET_DTYPE_U16) {
                        CHECK(read_elem<uint16_t>(s, k) == static_cast<uint16_t>(vals.at(k).as_double()));
                    } else if (s.dtype == CALIPER_NET_DTYPE_I64) {
                        int64_t want = 0;
                        REQUIRE(vals.at(k).get_i64(&want));
                        CHECK(read_elem<int64_t>(s, k) == want);
                    }
                }
            }

            wire::Message msg;
            const wire::DecodeResult res = wire::decode(bytes.data(), bytes.size(), &msg);
            INFO("decode error: " << res.message);
            REQUIRE(res.ok());
            CHECK(wire::message_type(msg) == f.type);
            if (std::string(wire::type_name(f.type)) != "?") {
                CHECK(std::string(wire::type_name(f.type)) == expected.find("type_name")->as_string());
            }

            std::vector<uint8_t> reenc;
            std::string ferr;
            REQUIRE_MESSAGE(wire::encode(msg, &reenc, &ferr, f.minor), ferr);
            if (stem == "ping_future" || stem == "scene_update_points_future") {
                wire::Message msg2;
                const wire::DecodeResult res2 = wire::decode(reenc.data(), reenc.size(), &msg2);
                REQUIRE(res2.ok());
                CHECK(res2.type == res.type);
            } else {
                CHECK(reenc == bytes);
            }
            ++checked;
        }
    }
    CHECK(checked >= 60);
}

TEST_CASE("wire golden invalid fixtures: v3 and v3_2 invalid frames rejected") {
    {
        const fs::path inv_dir = fixtures_dir() / "invalid";
        const Json expect = read_json(inv_dir / "expect.json");
        size_t count = 0;
        for (const auto& kv : expect.members()) {
            const std::string& filename = kv.first;
            const Json& expected = kv.second;
            const auto bytes = read_bin(inv_dir / filename);
            wire::Message msg;
            const wire::DecodeResult res = wire::decode(bytes.data(), bytes.size(), &msg);
            INFO("invalid fixture: " << filename);
            CHECK(res.status == wire::DecodeResult::Status::BadFrame);
            int64_t want_code = 0;
            if (const Json* cc = expected.find("close_code"); cc && cc->get_i64(&want_code)) {
                CHECK(res.close_code == want_code);
            }
            if (const Json* rn = expected.find("reason"); rn && rn->is_string()) {
                CHECK(res.reason == rn->as_string());
            }
            ++count;
        }
        CHECK(count >= 15);
    }

    {
        const fs::path inv32 = fixtures_dir() / "v3_2" / "invalid";
        const Json expect = read_json(inv32 / "expect.json");
        size_t count = 0;
        for (const auto& kv : expect.members()) {
            const std::string& filename = kv.first;
            const auto bytes = read_bin(inv32 / filename);
            wire::Message msg;
            const wire::DecodeResult res = wire::decode(bytes.data(), bytes.size(), &msg);
            INFO("v3_2 invalid fixture: " << filename);
            CHECK_FALSE(res.ok());
            ++count;
        }
        CHECK(count >= 50);
    }
}
