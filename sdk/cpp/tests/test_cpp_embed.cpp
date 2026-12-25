// test_cpp_embed.cpp: tests for Caliper::Embed (sdk/cpp/include/caliper/embed.hpp).
//
// Covers:
//   1. C ABI version preservation, PNG encoder RFC 1950/1951/2083 roundtrip,
//      Core RAII lifecycle, callbacks, and single-core refusal gates.
//   2. Offscreen rendering of all live view kinds, hello-world instrument load,
//      input/resize helpers, pause/remove, and PNG export verification.
//   3. End-to-end Caliper::Caliper -> Caliper::Embed live streaming over Wire
//      Protocol v3 (serve -> attach_url) and local shared memory (open_local ->
//      attach_session) on macOS.
//   4. Hidden native window mode (CALIPER_CANVAS_WINDOW on macOS) with CPU and
//      zero-copy MTLBuffer views and zero visible screen footprint.
#ifndef _CRT_SECURE_NO_WARNINGS
#  define _CRT_SECURE_NO_WARNINGS
#endif
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../../../tests/support/test_notice.h"
#include "embed_support.h"

TEST_CASE("embed/abi: version, colormap_lut, PNG writer roundtrip, and Core lifecycle gates") {
    // 1. C ABI version preservation
    CHECK(CALIPER_EMBED_VERSION_MINOR == 2);
    CHECK(caliper_embed_api_version() == static_cast<uint32_t>(CALIPER_EMBED_VERSION));
    CHECK(caliper::embed::api_version() == static_cast<uint32_t>(CALIPER_EMBED_VERSION));
    CHECK(((caliper::embed::api_version() >> 8) & 0xffu) == 2u);

    std::array<uint32_t, 256> lut{};
    CHECK(caliper::embed::colormap_lut(0, lut));
    CHECK((lut[0] >> 24) == 0xFFu);
    CHECK_FALSE(caliper::embed::colormap_lut(16, lut));
    CHECK_FALSE(caliper::embed::colormap_lut(-1, lut));

    // 2. Self-contained PNG encoder (multi-block stored deflate + strided rows)
    const fs::path scratch = fresh_scratch_dir("embed_png_unit");
    {
        // 200 x 100 x 4 = 80,000 bytes -> spans 2 stored deflate blocks (> 65535 bytes)
        const int W = 200;
        const int H = 100;
        const int stride = W * 4 + 16;  // extra padding per row
        std::vector<uint8_t> strided(static_cast<size_t>(H) * static_cast<size_t>(stride), 0xCCu);
        std::vector<uint8_t> tight(static_cast<size_t>(W) * static_cast<size_t>(H) * 4u, 0u);
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                const uint8_t px[4] = {
                    static_cast<uint8_t>((x * 3 + y) & 0xFF),
                    static_cast<uint8_t>((x + y * 5) & 0xFF),
                    static_cast<uint8_t>((x ^ y) & 0xFF),
                    255u,
                };
                std::memcpy(strided.data() + static_cast<size_t>(y) * static_cast<size_t>(stride) +
                                static_cast<size_t>(x) * 4u,
                            px, 4u);
                std::memcpy(tight.data() + (static_cast<size_t>(y) * static_cast<size_t>(W) +
                                            static_cast<size_t>(x)) *
                                               4u,
                            px, 4u);
            }
        }
        const fs::path png_path = scratch / "strided.png";
        REQUIRE(caliper::embed::write_png(png_path.string(), strided.data(), W, H, stride));
        const std::vector<uint8_t> encoded = read_file_bytes(png_path);
        std::vector<uint8_t> decoded;
        REQUIRE(verify_png_bytes(encoded, W, H, &decoded));
        CHECK(decoded == tight);

        // RgbaImage::save_png roundtrip
        caliper::embed::RgbaImage img_obj;
        img_obj.width = W;
        img_obj.height = H;
        img_obj.pixels = tight;
        CHECK_FALSE(img_obj.empty());
        CHECK(img_obj.pixel_count() == static_cast<size_t>(W) * static_cast<size_t>(H));
        const fs::path img_png = scratch / "rgba_image.png";
        REQUIRE(img_obj.save_png(img_png.string()));
        std::vector<uint8_t> decoded2;
        REQUIRE(verify_png_bytes(read_file_bytes(img_png), W, H, &decoded2));
        CHECK(decoded2 == tight);

        // Invalid inputs fail cleanly
        caliper::embed::RgbaImage empty_img;
        CHECK(empty_img.empty());
        CHECK_FALSE(empty_img.save_png((scratch / "empty.png").string()));
        CHECK_FALSE(caliper::embed::write_png((scratch / "bad.png").string(), nullptr, 4, 4));
        CHECK_FALSE(caliper::embed::write_png((scratch / "bad.png").string(), tight.data(), 0, 4));
        CHECK_FALSE(caliper::embed::write_png((scratch / "bad.png").string(), tight.data(), W, H, W * 4 - 1));
    }

    // 3. Core RAII lifecycle, callbacks, move semantics, and one-core-per-process refusal
    {
        std::mutex log_mu;
        std::vector<std::string> logs;

        caliper::embed::CoreOptions opts;
        opts.data_dir = (scratch / "core_data").string();
        opts.on_log = [&](int, const char* msg) {
            std::lock_guard<std::mutex> lk(log_mu);
            logs.emplace_back(msg ? msg : "");
        };

        // Unsupported platform renderer refuses cleanly via try_create
        {
            caliper::embed::CoreOptions bad_renderer = opts;
            embed_test::set_unsupported_renderer(bad_renderer);
            CHECK_FALSE(caliper::embed::Core::try_create(bad_renderer).has_value());
        }

        caliper::embed::Core core(opts);
        REQUIRE(static_cast<bool>(core));
        REQUIRE(core.raw() != nullptr);

        // Second core in same process is refused cleanly
        CHECK_FALSE(caliper::embed::Core::try_create(opts).has_value());
        CHECK_THROWS_AS(([&]() { caliper::embed::Core dup(opts); }()), std::runtime_error);

        // Move construction and move assignment preserve ownership & heap callback state
        caliper::embed::Core moved(std::move(core));
        CHECK_FALSE(static_cast<bool>(core));
        CHECK(core.view_count() == 0);
        CHECK(core.live_view_count() == 0);
        CHECK(core.poll() == -1);
        REQUIRE(static_cast<bool>(moved));

        core = std::move(moved);
        CHECK_FALSE(static_cast<bool>(moved));
        REQUIRE(static_cast<bool>(core));

        // Service vending works before canvas attach
        CHECK(core.get_service(CALIPER_METRICS_V1) != nullptr);
        CHECK(core.get_service("does.not.exist.v1") == nullptr);

        // Attaching an inactive Session fails honestly
        caliper::Session idle_session;
        CHECK_FALSE(core.attach(idle_session));
        CHECK_FALSE(core.last_error().empty());

        // Unsupported tensor dtype and unknown colormap name fail cleanly with last_error()
        std::vector<uint32_t> u32_vals(4, 1u);
        const auto u32_tv = caliper::TensorView::from_cpu(u32_vals.data(), caliper::DType::U32, {2, 2});
        CHECK_FALSE(core.view_tensor("bad_dt", u32_tv));
        CHECK_FALSE(core.last_error().empty());

        std::vector<float> f32_vals(4, 0.5f);
        caliper::embed::EmbedViewOptions bad_cmap;
        bad_cmap.cmap = "not_a_real_colormap";
        CHECK_FALSE(core.view_tensor("bad_cm", caliper::TensorView::from_vector(f32_vals, {2, 2}), bad_cmap));
        CHECK_FALSE(core.last_error().empty());

        // Callback captured core diagnostics ("renderer: ...")
        {
            std::lock_guard<std::mutex> lk(log_mu);
            bool saw_renderer = false;
            for (const auto& line : logs) {
                if (line.find("renderer:") != std::string::npos) saw_renderer = true;
            }
            CHECK(saw_renderer);
        }

        core.shutdown();
        core.shutdown();  // idempotent
        CHECK_FALSE(static_cast<bool>(core));

        // After shutdown, a fresh Core can be created again
        auto second = caliper::embed::Core::try_create(opts);
        REQUIRE(second.has_value());
        CHECK(second->raw() != nullptr);
    }
}

TEST_CASE("embed/abi: wrapper last_error persists across succeeding calls and updates on raw refusals") {
    const fs::path scratch = fresh_scratch_dir("embed_abi_wrapper_error");

    caliper::embed::CoreOptions opts;
    opts.data_dir = (scratch / "data").string();
#ifdef CALIPER_TEST_INSTRUMENTS_DIR
    opts.instruments_dir = CALIPER_TEST_INSTRUMENTS_DIR;
#endif

    caliper::embed::Core core(opts);
    REQUIRE(static_cast<bool>(core));
    CHECK(core.last_error().empty());

    // 1. Trigger a C++ wrapper refusal and verify the core holds the same record.
    CHECK(core.read_pixels().empty());
    const std::string initial_err = core.last_error();
    REQUIRE(initial_err.find("read_pixels:") != std::string::npos);
    CHECK(std::string(caliper_core_last_error(core.raw())) == initial_err);

    // 2. Every GPU-free succeeding or no-op call leaves the error text unchanged.
    CaliperInputEvent ev{};
    ev.type = CALIPER_EVENT_MOUSE_MOVE;
    ev.x = 5.0f;
    ev.y = 7.0f;
    core.event(ev);
    CHECK(core.last_error() == initial_err);

    core.resize(128, 96, 1.0f);
    CHECK(core.last_error() == initial_err);

    core.mouse_move(10.0f, 20.0f);
    CHECK(core.last_error() == initial_err);

    core.mouse_button(0, true, 10.0f, 20.0f);
    CHECK(core.last_error() == initial_err);

    core.mouse_scroll(0.0f, 1.0f);
    CHECK(core.last_error() == initial_err);

    core.key(0, false, 0u);
    CHECK(core.last_error() == initial_err);

    core.text('a');
    CHECK(core.last_error() == initial_err);

    core.focus(true);
    CHECK(core.last_error() == initial_err);

    core.set_paused(true);
    CHECK(core.paused());
    CHECK(core.last_error() == initial_err);
    core.set_paused(false);
    CHECK_FALSE(core.paused());
    CHECK(core.last_error() == initial_err);

    CHECK(core.get_service(CALIPER_METRICS_V1) != nullptr);
    CHECK(core.last_error() == initial_err);

    core.unload_instrument();
    CHECK(core.last_error() == initial_err);

    core.detach();
    CHECK(core.last_error() == initial_err);

    (void)core.poll();
    CHECK(core.last_error() == initial_err);

    (void)core.live_status();
    CHECK(core.last_error() == initial_err);

    // 3. A newer wrapper refusal replaces the previous refusal.
    std::vector<uint32_t> u32_vals(4, 1u);
    CHECK_FALSE(core.show_heatmap(
        "bad_dt", caliper::TensorView::from_cpu(u32_vals.data(), caliper::DType::U32, {2, 2})));
    const std::string dtype_err = core.last_error();
    REQUIRE(dtype_err.find("unsupported tensor dtype") != std::string::npos);
    CHECK(std::string(caliper_core_last_error(core.raw())) == dtype_err);

    // 4. A newer refusal through raw() replaces the earlier wrapper refusal.
    caliper_core_frame(core.raw());
    const std::string raw_frame_err = core.last_error();
    CHECK(raw_frame_err.find("no canvas attached") != std::string::npos);
    CHECK(raw_frame_err != dtype_err);
    CHECK(std::string(caliper_core_last_error(core.raw())) == raw_frame_err);

    CHECK(caliper_core_load_instrument(core.raw(), "ai.caliperapp.test.missing") == 0);
    const std::string raw_load_err = core.last_error();
    CHECK(raw_load_err.find("load_instrument:") != std::string::npos);
    CHECK(raw_load_err != raw_frame_err);
    CHECK(std::string(caliper_core_last_error(core.raw())) == raw_load_err);

    // 5. Another wrapper refusal replaces the core refusal and survives no-op calls.
    std::vector<float> f32_vals(4, 0.5f);
    caliper::embed::LiveApplyOptions bad_cmap;
    bad_cmap.cmap = "not_a_real_colormap";
    CHECK_FALSE(core.show_heatmap(
        "bad_cm", caliper::TensorView::from_vector(f32_vals, {2, 2}), bad_cmap));
    const std::string cmap_err = core.last_error();
    CHECK_FALSE(cmap_err.empty());
    CHECK(cmap_err != raw_load_err);
    CHECK(std::string(caliper_core_last_error(core.raw())) == cmap_err);

    core.unload_instrument();
    core.event(ev);
    CHECK(core.last_error() == cmap_err);

    // 6. Direct caliper_core_set_error ignores null core, updates Core::last_error, and clears on null.
    caliper_core_set_error(nullptr, "ignored");
    caliper_core_set_error(core.raw(), "custom wrapper refusal");
    CHECK(core.last_error() == "custom wrapper refusal");
    CHECK(std::string(caliper_core_last_error(core.raw())) == "custom wrapper refusal");
    caliper_core_set_error(core.raw(), nullptr);
    CHECK(core.last_error().empty());

    const std::string kNoCoreError =
        "caliper::embed::Core: core was shut down or moved from";
    core.shutdown();
    CHECK(core.last_error() == kNoCoreError);
}

TEST_CASE("embed/abi: last_error names shut-down or moved-from state when Core has no core") {
    const std::string kNoCoreError =
        "caliper::embed::Core: core was shut down or moved from";
    const fs::path scratch = fresh_scratch_dir("embed_abi_no_core_error");

    caliper::embed::CoreOptions opts;
    opts.data_dir = (scratch / "data").string();
#ifdef CALIPER_TEST_INSTRUMENTS_DIR
    opts.instruments_dir = CALIPER_TEST_INSTRUMENTS_DIR;
#endif

    std::vector<float> f32_vals(4, 0.5f);
    const caliper::TensorView tensor = caliper::TensorView::from_vector(f32_vals, {2, 2});

    // 1. After shutdown(): last_error names the state immediately and after refused calls.
    {
        caliper::embed::Core core(opts);
        REQUIRE(static_cast<bool>(core));
        CHECK(core.last_error().empty());

        CHECK(core.read_pixels().empty());
        REQUIRE(core.last_error().find("read_pixels:") != std::string::npos);

        core.shutdown();
        CHECK_FALSE(static_cast<bool>(core));
        CHECK_FALSE(core.valid());
        CHECK(core.raw() == nullptr);
        CHECK(core.last_error() == kNoCoreError);

        CHECK(core.read_pixels().empty());
        CHECK(core.last_error() == kNoCoreError);
        CHECK_FALSE(core.render_png((scratch / "after_shutdown.png").string()));
        CHECK(core.last_error() == kNoCoreError);
        CHECK_FALSE(core.attach_offscreen(64, 64));
        CHECK(core.last_error() == kNoCoreError);
        CHECK_FALSE(core.load_instrument("ai.caliperapp.hello-world"));
        CHECK(core.last_error() == kNoCoreError);
        CHECK_FALSE(core.show_heatmap("h", tensor));
        CHECK(core.last_error() == kNoCoreError);
        CHECK(core.poll() == -1);
        CHECK(core.last_error() == kNoCoreError);
        CHECK(core.get_service(CALIPER_METRICS_V1) == nullptr);
        core.frame();
        core.resize(64, 64);
        core.shutdown();
        CHECK(core.last_error() == kNoCoreError);
    }

    // 2. After move construction and move assignment: moved-from objects name the state,
    //    and moving a live Core back into a previously moved-from object restores live state.
    {
        caliper::embed::Core src(opts);
        REQUIRE(static_cast<bool>(src));
        CHECK(src.last_error().empty());

        caliper::embed::Core dst(std::move(src));
        CHECK_FALSE(static_cast<bool>(src));
        CHECK_FALSE(src.valid());
        CHECK(src.raw() == nullptr);
        REQUIRE(static_cast<bool>(dst));
        CHECK(dst.last_error().empty());
        CHECK(src.last_error() == kNoCoreError);

        CHECK(src.read_pixels().empty());
        CHECK(src.last_error() == kNoCoreError);
        CHECK_FALSE(src.render_png((scratch / "after_move_ctor.png").string()));
        CHECK(src.last_error() == kNoCoreError);
        CHECK_FALSE(src.attach_offscreen(64, 64));
        CHECK_FALSE(src.load_instrument("ai.caliperapp.hello-world"));
        CHECK(src.poll() == -1);
        CHECK(src.last_error() == kNoCoreError);
        CHECK(dst.last_error().empty());

        src = std::move(dst);
        REQUIRE(static_cast<bool>(src));
        CHECK(src.last_error().empty());
        CHECK_FALSE(static_cast<bool>(dst));
        CHECK_FALSE(dst.valid());
        CHECK(dst.raw() == nullptr);
        CHECK(dst.last_error() == kNoCoreError);

        CHECK(dst.read_pixels().empty());
        CHECK(dst.last_error() == kNoCoreError);
        CHECK_FALSE(dst.render_png((scratch / "after_move_assign.png").string()));
        CHECK(dst.last_error() == kNoCoreError);
        CHECK_FALSE(dst.attach_offscreen(64, 64));
        CHECK_FALSE(dst.load_instrument("ai.caliperapp.hello-world"));
        CHECK(dst.poll() == -1);
        CHECK(dst.last_error() == kNoCoreError);
        CHECK(src.last_error().empty());

        src.shutdown();
        CHECK(src.last_error() == kNoCoreError);
    }
}

TEST_CASE("embed/offscreen: all live view kinds, hello-world instrument, resize, and PNG export") {
    const fs::path scratch = fresh_scratch_dir("embed_offscreen");

    caliper::embed::CoreOptions opts;
    opts.data_dir = (scratch / "data").string();
#ifdef CALIPER_TEST_INSTRUMENTS_DIR
    opts.instruments_dir = CALIPER_TEST_INSTRUMENTS_DIR;
#endif

    caliper::embed::Core core(opts);
    const int W = 640;
    const int H = 480;
    if (!core.attach_offscreen(W, H, 1.0f)) {
        handle_no_gpu("offscreen attach failed: " + core.last_error());
        return;
    }
    REQUIRE(core.canvas_attached());
    REQUIRE(core.is_offscreen());
    CHECK(core.canvas_width() == W);
    CHECK(core.canvas_height() == H);

    // Keep the empty canvas for comparison with the exported frame.
    core.frame();
    const caliper::embed::RgbaImage clear_img = core.read_pixels();
    REQUIRE_FALSE(clear_img.empty());
    CHECK(clear_img.width == W);
    CHECK(clear_img.height == H);

    // 1. Heatmap (2-D f32, auto-range over [-2, 4])
    const int hm_w = 64, hm_h = 48;
    std::vector<float> hm_data = make_ramp_f32(hm_w, hm_h, -2.0f, 4.0f);
    caliper::embed::LiveApplyOptions hm_opts;
    hm_opts.cmap = "viridis";
    hm_opts.seq = 1;
    hm_opts.step = 10;
    REQUIRE_MESSAGE(
        core.show_heatmap("hm", caliper::TensorView::from_vector(hm_data, {hm_h, hm_w}), hm_opts),
        core.last_error());

    auto hm_info = core.live_view_info("hm");
    REQUIRE(hm_info.has_value());
    CHECK(hm_info->kind == CALIPER_LIVE_KIND_HEATMAP);
    CHECK(hm_info->width == hm_w);
    CHECK(hm_info->height == hm_h);
    CHECK(hm_info->step == 10);
    const caliper::embed::RgbaImage hm_px = core.live_view_readback("hm");
    REQUIRE_FALSE(hm_px.empty());
    CHECK(hm_px.width == hm_w);
    CHECK(hm_px.height == hm_h);
    CHECK(has_nonzero_rgb(hm_px));

    // 2. Image (3-D u8 RGBA)
    const int img_w = 32, img_h = 24;
    std::vector<uint8_t> rgba(static_cast<size_t>(img_w) * static_cast<size_t>(img_h) * 4u, 0u);
    for (size_t i = 0; i < rgba.size(); i += 4u) {
        rgba[i + 0u] = static_cast<uint8_t>((i / 4u) & 0xFFu);
        rgba[i + 1u] = static_cast<uint8_t>(((i / 4u) * 3u) & 0xFFu);
        rgba[i + 2u] = 200u;
        rgba[i + 3u] = 255u;
    }
    REQUIRE_MESSAGE(
        core.show_image("img", caliper::TensorView::from_vector(rgba, {img_h, img_w, 4})),
        core.last_error());
    const caliper::embed::RgbaImage img_px = core.live_view_readback("img");
    REQUIRE_FALSE(img_px.empty());
    CHECK(img_px.pixels == rgba);

    // 3. Series (1-D f32) + ring wrap check
    std::vector<float> series_vals = {1.5f, 0.75f, 0.5f, 0.25f};
    REQUIRE_MESSAGE(core.show_series("loss", caliper::TensorView::from_vector(series_vals)),
                    core.last_error());
    const std::vector<float> got_series = core.live_view_values("loss");
    REQUIRE(got_series.size() == series_vals.size());
    for (size_t i = 0; i < series_vals.size(); ++i) {
        CHECK(got_series[i] == doctest::Approx(series_vals[i]));
    }
    // Wrapped ring of capacity 4 with total=6: oldest-first indices are [2, 3, 0, 1]
    REQUIRE(core.show_series("loss", caliper::TensorView::from_vector(series_vals), 6u));
    const std::vector<float> wrapped = core.live_view_values("loss");
    REQUIRE(wrapped.size() == 4u);
    CHECK(wrapped[0] == doctest::Approx(0.5f));
    CHECK(wrapped[1] == doctest::Approx(0.25f));
    CHECK(wrapped[2] == doctest::Approx(1.5f));
    CHECK(wrapped[3] == doctest::Approx(0.75f));

    // 4. Histogram (1-D f32 bins over [-1, 1])
    std::vector<float> bins = {2.0f, 7.0f, 11.0f, 4.0f};
    REQUIRE_MESSAGE(
        core.show_histogram("hist", caliper::TensorView::from_vector(bins), -1.0f, 1.0f),
        core.last_error());
    const std::vector<float> got_bins = core.live_view_values("hist");
    REQUIRE(got_bins.size() == bins.size());
    for (size_t i = 0; i < bins.size(); ++i) {
        CHECK(got_bins[i] == doctest::Approx(bins[i]));
    }

    // 5. Points (Metal renderer on macOS; honest refusal on Vulkan/Windows)
    const int n_pts = 64;
    std::vector<float> xyz(static_cast<size_t>(n_pts) * 3u, 0.0f);
    std::vector<float> labels(static_cast<size_t>(n_pts), 0.0f);
    for (int i = 0; i < n_pts; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(n_pts);
        xyz[static_cast<size_t>(i) * 3u + 0u] = std::cos(t * 6.283185f);
        xyz[static_cast<size_t>(i) * 3u + 1u] = t * 2.0f - 1.0f;
        xyz[static_cast<size_t>(i) * 3u + 2u] = std::sin(t * 6.283185f);
        labels[static_cast<size_t>(i)] = static_cast<float>(i % 4);
    }
    caliper::embed::LivePointsOptions pts_opts;
    pts_opts.points_dims = 3;
    pts_opts.label_count = 4;
    if (embed_test::has_points()) {
        REQUIRE_MESSAGE(
            core.show_points("pts", caliper::TensorView::from_vector(xyz, {n_pts, 3}),
                             caliper::TensorView::from_vector(labels, {n_pts}), pts_opts),
            core.last_error());
        CHECK(core.live_view_count() == 5);
    } else {
        CHECK_FALSE(core.show_points("pts", caliper::TensorView::from_vector(xyz, {n_pts, 3}),
                                     caliper::TensorView::from_vector(labels, {n_pts}), pts_opts));
        CHECK_FALSE(core.last_error().empty());
        CHECK(core.live_view_count() == 4);
    }

#ifdef CALIPER_TEST_INSTRUMENTS_DIR
    REQUIRE_MESSAGE(core.load_instrument("ai.caliperapp.hello-world"), core.last_error());
#endif

    // Input helpers do not fault
    core.focus(true);
    core.mouse_move(120.0f, 80.0f);
    core.mouse_button(0, true, 120.0f, 80.0f);
    core.mouse_button(0, false, 120.0f, 80.0f);
    core.mouse_scroll(0.0f, 1.0f);
    core.key(0, false, CALIPER_MOD_SHIFT);
    core.text('a');

    // Render and export PNG
    const fs::path png_path = scratch / "offscreen_all_views.png";
    REQUIRE_MESSAGE(core.render_png(png_path.string(), 4), core.last_error());

    const std::vector<uint8_t> png_bytes = read_file_bytes(png_path);
    std::vector<uint8_t> decoded_rgba;
    REQUIRE(verify_png_bytes(png_bytes, W, H, &decoded_rgba));

    const caliper::embed::RgbaImage rendered = core.read_pixels();
    REQUIRE_FALSE(rendered.empty());
    CHECK(decoded_rgba == rendered.pixels);
    CHECK(rendered.pixels != clear_img.pixels);

    embed_test::verify_points(core, n_pts);

    // Direct embed v1.2 view_tensor + view_count + remove_view
    std::vector<float> plain_hm = make_ramp_f32(16, 16, 0.0f, 1.0f);
    const int views_before = core.view_count();
    REQUIRE(core.view_tensor("plain_view", caliper::TensorView::from_vector(plain_hm, {16, 16})));
    CHECK(core.view_count() == views_before + 1);
    CHECK(core.remove_view("plain_view"));
    CHECK(core.view_count() == views_before);

    // Pause flag & view removal
    CHECK_FALSE(core.paused());
    core.set_paused(true);
    CHECK(core.paused());
    core.set_paused(false);
    CHECK_FALSE(core.paused());

    const int before_remove = core.live_view_count();
    CHECK(core.remove_live_view("hm"));
    CHECK(core.live_view_count() == before_remove - 1);

    // Resize preserves HiDPI scale by default and invalidates offscreen readback
    // until frame() renders at the resized dimensions.
    core.resize(640, 480, 2.0f);
    CHECK(core.content_scale() == doctest::Approx(2.0f));
    core.frame();

    // Height-growing resize (640x480 -> 320x960) preserves HiDPI scale and refuses
    // read_pixels() before frame() rather than overflowing the previous frame buffer.
    core.resize(320, 960);
    CHECK(core.content_scale() == doctest::Approx(2.0f));
    CHECK(core.canvas_width() == 320);
    CHECK(core.canvas_height() == 960);

    const caliper::embed::RgbaImage pre_tall = core.read_pixels();
    CHECK(pre_tall.empty());
    CHECK_FALSE(core.last_error().empty());

    core.frame();
    const caliper::embed::RgbaImage tall = core.read_pixels();
    REQUIRE_FALSE(tall.empty());
    CHECK(tall.width == 320);
    CHECK(tall.height == 960);
    CHECK(tall.pixels.size() == static_cast<size_t>(320) * 960u * 4u);

    // Shrinking resize (320x960 -> 320x240) likewise refuses read_pixels() before
    // frame() and returns valid pixels at the shrunk dimensions after frame().
    core.resize(320, 240, 1.0f);
    CHECK(core.content_scale() == doctest::Approx(1.0f));
    CHECK(core.canvas_width() == 320);
    CHECK(core.canvas_height() == 240);

    const caliper::embed::RgbaImage pre_shrink = core.read_pixels();
    CHECK(pre_shrink.empty());
    CHECK_FALSE(core.last_error().empty());

    core.frame();
    const caliper::embed::RgbaImage shrunk = core.read_pixels();
    REQUIRE_FALSE(shrunk.empty());
    CHECK(shrunk.width == 320);
    CHECK(shrunk.height == 240);
    CHECK(shrunk.pixels.size() == static_cast<size_t>(320) * 240u * 4u);

    // Negative shape dimensions and stride overflow are rejected cleanly
    std::vector<float> dummy(4, 1.0f);
    CHECK_FALSE(core.view_tensor("neg_dim", caliper::TensorView::from_cpu(dummy.data(), caliper::DType::F32, {-2, 2})));
    CHECK_FALSE(core.last_error().empty());

    core.unload_instrument();
}

TEST_CASE("embed/offscreen: last_error survives succeeding calls and updates on raw refusals") {
    const fs::path scratch = fresh_scratch_dir("embed_offscreen_error_lifetime");

    caliper::embed::CoreOptions opts;
    opts.data_dir = (scratch / "data").string();
#ifdef CALIPER_TEST_INSTRUMENTS_DIR
    opts.instruments_dir = CALIPER_TEST_INSTRUMENTS_DIR;
#endif

    caliper::embed::Core core(opts);
    if (!core.attach_offscreen(256, 256, 1.0f)) {
        handle_no_gpu("offscreen attach failed: " + core.last_error());
        return;
    }

    // 1. Trigger a wrapper refusal and verify the core holds the same text.
    std::vector<uint32_t> u32_vals(4, 1u);
    CHECK_FALSE(core.show_heatmap(
        "bad_dt", caliper::TensorView::from_cpu(u32_vals.data(), caliper::DType::U32, {2, 2})));
    const std::string wrapper_err = core.last_error();
    REQUIRE(wrapper_err.find("unsupported tensor dtype") != std::string::npos);
    CHECK(std::string(caliper_core_last_error(core.raw())) == wrapper_err);

    // 2. Succeeding offscreen calls do not clear the error text.
    core.frame();
    CHECK(core.last_error() == wrapper_err);

#ifdef CALIPER_TEST_INSTRUMENTS_DIR
    REQUIRE_MESSAGE(core.load_instrument("ai.caliperapp.hello-world"), core.last_error());
    CHECK(core.last_error() == wrapper_err);
#endif

    std::vector<float> hm_data = make_ramp_f32(16, 16, 0.0f, 1.0f);
    REQUIRE_MESSAGE(
        core.show_heatmap("ok_hm", caliper::TensorView::from_vector(hm_data, {16, 16})),
        core.last_error());
    CHECK(core.last_error() == wrapper_err);

    std::vector<float> series_vals = {1.0f, 0.5f, 0.25f};
    REQUIRE_MESSAGE(
        core.show_series("ok_loss", caliper::TensorView::from_vector(series_vals)),
        core.last_error());
    CHECK(core.last_error() == wrapper_err);

    core.set_paused(true);
    REQUIRE_MESSAGE(
        core.show_heatmap("ok_hm", caliper::TensorView::from_vector(hm_data, {16, 16})),
        core.last_error());
    CHECK(core.last_error() == wrapper_err);
    core.set_paused(false);
    CHECK(core.last_error() == wrapper_err);

    core.mouse_move(20.0f, 30.0f);
    CHECK(core.last_error() == wrapper_err);

    core.resize(192, 160, 1.0f);
    CHECK(core.last_error() == wrapper_err);

    core.frame();
    CHECK(core.last_error() == wrapper_err);
    CHECK_FALSE(core.read_pixels().empty());
    CHECK(core.last_error() == wrapper_err);

    core.unload_instrument();
    CHECK(core.last_error() == wrapper_err);

    // 3. A newer refusal through raw() replaces the earlier wrapper refusal.
    CHECK(caliper_core_load_instrument(core.raw(), "ai.caliperapp.test.missing") == 0);
    const std::string raw_err = core.last_error();
    CHECK(raw_err.find("ai.caliperapp.test.missing") != std::string::npos);
    CHECK(raw_err != wrapper_err);
    CHECK(std::string(caliper_core_last_error(core.raw())) == raw_err);

    // 4. Succeeding calls still preserve the core refusal.
    core.frame();
    CHECK(core.last_error() == raw_err);
}
