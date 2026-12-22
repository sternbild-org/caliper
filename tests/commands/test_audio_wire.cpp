// test_audio_wire.cpp: Wire 3.2 CALIPER_NET_KIND_AUDIO codec, Hub and NetSender
// capability gating, and GET /v0/audio Condition 4 security tests.
#include "audio_wire_fixture.h"

TEST_SUITE("audio") {

TEST_CASE("audio wire 3.2: VIEWS and SNAPSHOT round-trip with sample_rate, stats, and stamp") {
    wire::Views views_out;
    views_out.views.push(make_audio_view_entry(1, "speech_mono", 8, 1, 16000));
    views_out.views.push(make_audio_view_entry(2, "speech_stereo", 16, 2, 48000));

    Bytes encoded_views;
    std::string err;
    REQUIRE_MESSAGE(wire::encode(views_out, &encoded_views, &err), err);
    // Header minor must stay 1 while 3.2 is draft (bytes 4..5 = u16 major, bytes 6..7 = u16 minor).
    REQUIRE(encoded_views.size() >= CALIPER_NET_HEADER_BYTES);
    CHECK((uint16_t(encoded_views[4]) | (uint16_t(encoded_views[5]) << 8)) == CALIPER_NET_PROTOCOL_MAJOR);
    CHECK((uint16_t(encoded_views[6]) | (uint16_t(encoded_views[7]) << 8)) == CALIPER_NET_PROTOCOL_MINOR);

    wire::Message decoded_views_msg;
    const auto vr = wire::decode(encoded_views.data(), encoded_views.size(), &decoded_views_msg);
    REQUIRE_MESSAGE(vr.ok(), vr.message);
    const auto* views_in = std::get_if<wire::Views>(&decoded_views_msg);
    REQUIRE(views_in != nullptr);
    REQUIRE(views_in->views.size() == 2);
    CHECK(json_i64(views_in->views.at(0).find("kind")) == CALIPER_NET_KIND_AUDIO);
    CHECK(json_i64(views_in->views.at(0).find("sample_rate")) == 16000);
    CHECK(json_i64(views_in->views.at(1).find("sample_rate")) == 48000);

    // Stereo float32 SNAPSHOT round-trip with stats and stamp.
    std::vector<float> pcm(32);
    for (size_t i = 0; i < pcm.size(); ++i) {
        pcm[i] = -0.5f + static_cast<float>(i) * (1.0f / 31.0f);
    }
    const int64_t stamp_vals[2] = {42, 1700000000000000000LL};

    wire::Snapshot snap_out;
    snap_out.sub = 7;
    snap_out.view = "speech_stereo";
    snap_out.seq = 3;
    snap_out.stamp_ns = 99999;
    snap_out.kind = CALIPER_NET_KIND_AUDIO;
    snap_out.sample_rate = 48000;
    snap_out.stats = {-0.5, 0.5, 0.298142};
    snap_out.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {16, 2},
                                       reinterpret_cast<const uint8_t*>(pcm.data()), pcm.size() * sizeof(float));
    snap_out.stamp = wire::Section::make("stamp", CALIPER_NET_DTYPE_I64, {2},
                                        reinterpret_cast<const uint8_t*>(stamp_vals), sizeof(stamp_vals));

    Bytes encoded_snap;
    REQUIRE_MESSAGE(wire::encode(snap_out, &encoded_snap, &err), err);
    CHECK((uint16_t(encoded_snap[4]) | (uint16_t(encoded_snap[5]) << 8)) == CALIPER_NET_PROTOCOL_MAJOR);
    CHECK((uint16_t(encoded_snap[6]) | (uint16_t(encoded_snap[7]) << 8)) == CALIPER_NET_PROTOCOL_MINOR);

    wire::Message decoded_snap_msg;
    const auto sr = wire::decode(encoded_snap.data(), encoded_snap.size(), &decoded_snap_msg);
    REQUIRE_MESSAGE(sr.ok(), sr.message);
    const auto* snap_in = std::get_if<wire::Snapshot>(&decoded_snap_msg);
    REQUIRE(snap_in != nullptr);
    CHECK(snap_in->kind == CALIPER_NET_KIND_AUDIO);
    CHECK(snap_in->sample_rate == 48000);
    CHECK(snap_in->data.dtype == CALIPER_NET_DTYPE_F32);
    CHECK(snap_in->data.shape == std::vector<int64_t>{16, 2});
    REQUIRE(snap_in->data.size == pcm.size() * sizeof(float));
    CHECK(std::memcmp(snap_in->data.data, pcm.data(), snap_in->data.size) == 0);
    REQUIRE(snap_in->stats.size() == 3);
    CHECK(snap_in->stats[0] == doctest::Approx(-0.5));
    CHECK(snap_in->stats[1] == doctest::Approx(0.5));
    CHECK(snap_in->stats[2] == doctest::Approx(0.298142));
    REQUIRE(snap_in->stamp.has_value());
    REQUIRE(snap_in->stamp->size == sizeof(stamp_vals));
    int64_t got_stamp[2] = {0, 0};
    std::memcpy(got_stamp, snap_in->stamp->data, sizeof(got_stamp));
    CHECK(got_stamp[0] == 42);
    CHECK(got_stamp[1] == 1700000000000000000LL);
}

TEST_CASE("audio wire 3.2: rejects invalid VIEWS and SNAPSHOT fields") {
    auto decode_views_json = [](Json entry) -> wire::DecodeResult {
        wire::Views v;
        v.views.push(std::move(entry));
        Bytes raw;
        REQUIRE(wire::encode(v, &raw));
        wire::Message out;
        return wire::decode(raw.data(), raw.size(), &out);
    };

    // Valid baseline passes.
    CHECK(decode_views_json(make_audio_view_entry(1, "ok", 16, 2, 48000)).ok());

    // Bad sample rates.
    CHECK_FALSE(decode_views_json(make_audio_view_entry(1, "lo", 16, 1, 7999)).ok());
    CHECK_FALSE(decode_views_json(make_audio_view_entry(1, "hi", 16, 1, 192001)).ok());
    {
        Json e = make_audio_view_entry(1, "missing_sr", 16, 1, 48000);
        // Build without sample_rate.
        Json no_sr = Json::object();
        no_sr.set("id", uint64_t(1));
        no_sr.set("name", "missing_sr");
        no_sr.set("kind", int64_t(CALIPER_NET_KIND_AUDIO));
        no_sr.set("sources", *e.find("sources"));
        no_sr.set("default", Json::object());
        CHECK_FALSE(decode_views_json(std::move(no_sr)).ok());
    }
    {
        Json e = make_audio_view_entry(1, "float_sr", 16, 1, 48000);
        e.set("sample_rate", 44100.5);
        CHECK_FALSE(decode_views_json(std::move(e)).ok());
    }

    // Channels-first [2, 1000], 3-channel [100, 3], zero frames, oversize.
    CHECK_FALSE(decode_views_json(make_audio_view_entry(1, "ch_first", 2, 1000, 48000)).ok());
    CHECK_FALSE(decode_views_json(make_audio_view_entry(1, "three_ch", 100, 3, 48000)).ok());
    CHECK_FALSE(decode_views_json(make_audio_view_entry(1, "zero_f", 0, 1, 48000)).ok());
    CHECK_FALSE(decode_views_json(make_audio_view_entry(1, "big_mono", CALIPER_NET_AUDIO_MAX_FRAMES + 1, 1, 48000)).ok());
    CHECK_FALSE(decode_views_json(make_audio_view_entry(1, "big_stereo", (CALIPER_NET_AUDIO_MAX_FRAMES / 2) + 1, 2, 48000)).ok());

    // Non-empty default data_view.
    {
        Json e = make_audio_view_entry(1, "bad_def", 16, 1, 48000);
        Json dv = Json::object();
        dv.set("source", "samples");
        e.set("default", std::move(dv));
        CHECK_FALSE(decode_views_json(std::move(e)).ok());
    }

    // Wrong dtype in VIEWS source.
    {
        Json e = make_audio_view_entry(1, "bad_dt", 16, 1, 48000);
        Json srcs = Json::array();
        Json src = *e.find("sources")->at(0).find("dims");
        Json bad_src = Json::object();
        bad_src.set("name", "samples");
        bad_src.set("dtype", "u8");
        bad_src.set("dims", std::move(src));
        srcs.push(std::move(bad_src));
        e.set("sources", std::move(srcs));
        CHECK_FALSE(decode_views_json(std::move(e)).ok());
    }

    // SNAPSHOT decode rejections via wire::encode_head + wire::decode.
    auto decode_snap = [](const wire::Snapshot& s) -> wire::DecodeResult {
        Bytes raw;
        REQUIRE(wire::encode(s, &raw));
        wire::Message out;
        return wire::decode(raw.data(), raw.size(), &out);
    };

    std::vector<float> buf(32, 0.25f);
    auto base_snap = [&]() {
        wire::Snapshot s;
        s.sub = 1;
        s.view = "a";
        s.seq = 1;
        s.stamp_ns = 100;
        s.kind = CALIPER_NET_KIND_AUDIO;
        s.sample_rate = 48000;
        s.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {16, 2},
                                    reinterpret_cast<const uint8_t*>(buf.data()), buf.size() * sizeof(float));
        return s;
    };

    CHECK(decode_snap(base_snap()).ok());

    {
        auto s = base_snap();
        s.sample_rate = 0;
        CHECK_FALSE(decode_snap(s).ok());
    }
    {
        auto s = base_snap();
        s.sample_rate = 7999;
        CHECK_FALSE(decode_snap(s).ok());
    }
    {
        auto s = base_snap();
        s.sample_rate = 192001;
        CHECK_FALSE(decode_snap(s).ok());
    }
    {
        auto s = base_snap();
        s.data.dtype = CALIPER_NET_DTYPE_I32;
        CHECK_FALSE(decode_snap(s).ok());
    }
    {
        auto s = base_snap();
        s.data.shape = {32};
        CHECK_FALSE(decode_snap(s).ok());
    }
    {
        auto s = base_snap();
        s.data.shape = {2, 16};  // channels-first rejected
        CHECK_FALSE(decode_snap(s).ok());
    }
    {
        std::vector<float> three_ch(30, 0.0f);
        auto s = base_snap();
        s.data.shape = {10, 3};
        s.data.data = reinterpret_cast<const uint8_t*>(three_ch.data());
        s.data.size = three_ch.size() * sizeof(float);
        CHECK_FALSE(decode_snap(s).ok());
    }
    {
        auto s = base_snap();
        s.stats = {-1.0, 1.0};  // must be 3 floats if present
        CHECK_FALSE(decode_snap(s).ok());
    }
}

}  // TEST_SUITE("audio")
