#include "embed_support.h"
#include "test_hidden_window_mac.h"
#include "test_metal_buf.h"
#include <unistd.h>

namespace embed_test {
constexpr bool kHasDrawHost = CALIPER_CPP_TEST_HAS_DRAW_HOST != 0;
bool has_points() { return kHasDrawHost; }
void set_unsupported_renderer(caliper::embed::CoreOptions& options) { options.renderer = CALIPER_RENDERER_VULKAN; }
void verify_points(caliper::embed::Core& core, int n_pts) {
    auto pts_info = core.live_view_info("pts");
    if (!has_points()) {
        CHECK_FALSE(pts_info.has_value());
        return;
    }
    // Points render target exists after frames and reads back non-empty
    REQUIRE(pts_info.has_value());
    CHECK(pts_info->width > 0);
    CHECK(pts_info->height > 0);
    CHECK(pts_info->count == n_pts);
    CHECK(core.live_view_read_done("pts"));
    const caliper::embed::RgbaImage pts_px = core.live_view_readback("pts");
    REQUIRE_FALSE(pts_px.empty());
    CHECK(has_nonzero_rgb(pts_px));

    // 2-D CPU points auto-padding ((N, 2) -> (N, 3)) with continuous aux colormap
    std::vector<float> xy2d = {0.0f, 0.0f, 1.0f, 0.0f, 0.5f, 1.0f, -0.5f, 0.5f};
    std::vector<float> aux_vals = {0.0f, 0.33f, 0.66f, 1.0f};
    caliper::embed::LivePointsOptions pts2d_opts;
    pts2d_opts.cmap = "plasma";
    REQUIRE_MESSAGE(
        core.show_points("pts2d", caliper::TensorView::from_vector(xy2d, {4, 2}),
                         caliper::TensorView::from_vector(aux_vals, {4}), pts2d_opts),
        core.last_error());
    core.pump_frames(2);
    auto pts2d_info = core.live_view_info("pts2d");
    REQUIRE(pts2d_info.has_value());
    CHECK(pts2d_info->count == 4);
    CHECK(core.remove_live_view("pts2d"));
}
}

TEST_CASE("embed/live-net: Caliper::Caliper serve() -> Caliper::Embed attach(session) over wire v3") {
    const fs::path scratch = fresh_scratch_dir("embed_live_net");

    caliper::Session sess;
    caliper::ServeOptions sopt;
    sopt.port = 0;
    sopt.script = "embed_net_e2e";
    sopt.control = true;
    sess.serve(sopt);
    REQUIRE(sess.serving());

    // Publish heatmap + series + 3.2 scene boxes
    const int hm_w = 32, hm_h = 24;
    std::vector<float> hm = make_ramp_f32(hm_w, hm_h, 0.0f, 10.0f);
    caliper::ShowOptions show_opts;
    show_opts.cmap = "magma";
    show_opts.rate_hz = 0.0;
    REQUIRE(sess.show(caliper::TensorView::from_vector(hm, {hm_h, hm_w}), "weights", show_opts));

    REQUIRE(sess.series(2.0, "loss"));
    REQUIRE(sess.series(1.0, "loss"));
    REQUIRE(sess.series(0.5, "loss"));
    REQUIRE(sess.series(0.25, "loss"));

    caliper::Scene sc = sess.scene("boxes_scene", true);
    std::vector<float> centers = {0.0f, 0.0f, 0.0f, 2.0f, 0.5f, -1.0f};
    std::vector<float> half_sizes = {0.5f, 0.5f, 0.5f, 0.4f, 0.4f, 0.4f};
    caliper::SceneBoxesOptions box_opts;
    box_opts.color = std::array<uint8_t, 4>{255u, 140u, 32u, 255u};
    box_opts.fill = true;
    box_opts.rate_hz = 0.0;
    REQUIRE(sc.boxes("boxes", caliper::TensorView::from_vector(centers, {2, 3}),
                     caliper::TensorView::from_vector(half_sizes, {2, 3}), box_opts));

    std::string scene_notice;
    caliper::embed::CoreOptions core_opts;
    if constexpr (!embed_test::kHasDrawHost) {
        // The frame thread reports the refusal through the core callback. The view stays open.
        core_opts.on_log = [&scene_notice](int, const char* message) {
            if (std::strstr(message, "live: scene 'boxes_scene':") == message) scene_notice = message;
        };
    }
    core_opts.data_dir = (scratch / "data").string();
    caliper::embed::Core core(core_opts);
    if (!core.attach_offscreen(640, 480, 1.0f)) {
        handle_no_gpu("offscreen attach failed (live-net): " + core.last_error());
        sess.close();
        return;
    }
    core.frame();
    const auto clear = core.read_pixels();
    REQUIRE_FALSE(clear.empty());

    REQUIRE_MESSAGE(core.attach(sess), core.last_error());
    REQUIRE(core.live_attached());

    // Wait for the heatmap, the series and either a scene target or its refusal.
    for (;;) {
        core.frame();
        const auto loss_vals = core.live_view_values("loss");
        const auto hm_info = core.live_view_info("weights");
        const auto sc_info = core.live_view_info("boxes_scene");
        const bool scene_ready = embed_test::kHasDrawHost ? sc_info && sc_info->width > 0 : !scene_notice.empty();
        if (loss_vals.size() >= 4 && hm_info && hm_info->width == hm_w && scene_ready) break;
        REQUIRE_MESSAGE(core.live_attached(), core.last_error());
    }
    // A scene with a refusal notice still counts as a view.
    CHECK(core.live_view_count() == 3);

    const CaliperLiveStatus st = core.live_status();
    CHECK(st.attached == 1);
    CHECK(st.client_alive == 1);
    CHECK(st.views == 3);

    const std::vector<float> loss = core.live_view_values("loss");
    REQUIRE(loss.size() == 4u);
    CHECK(loss[0] == doctest::Approx(2.0f));
    CHECK(loss[1] == doctest::Approx(1.0f));
    CHECK(loss[2] == doctest::Approx(0.5f));
    CHECK(loss[3] == doctest::Approx(0.25f));

    const caliper::embed::RgbaImage hm_px = core.live_view_readback("weights");
    REQUIRE_FALSE(hm_px.empty());
    CHECK(hm_px.width == hm_w);
    CHECK(hm_px.height == hm_h);
    CHECK(has_nonzero_rgb(hm_px));

    if constexpr (embed_test::kHasDrawHost) core.pump_frames(2);
    const caliper::embed::RgbaImage scene_px = core.live_view_readback("boxes_scene");
    if constexpr (embed_test::kHasDrawHost) {
        REQUIRE_FALSE(scene_px.empty());
        CHECK(scene_px.width > 0);
        CHECK(scene_px.height > 0);
    } else {
        CHECK_MESSAGE(scene_notice.find("scene.pieces_unavailable") != std::string::npos, scene_notice);
        CHECK(scene_px.empty());
    }

    // Resetting the live status window succeeds
    const CaliperLiveStatus st_reset = core.live_status(true);
    CHECK(st_reset.attached == 1);

    core.pump_frames(3);
    const caliper::embed::RgbaImage canvas = core.read_pixels();
    REQUIRE_FALSE(canvas.empty());
    CHECK(canvas.pixels != clear.pixels);

    const fs::path png_path = scratch / "live_net.png";
    REQUIRE(core.render_png(png_path.string(), 2));
    CHECK(verify_png_bytes(read_file_bytes(png_path), 640, 480));

    core.detach();
    CHECK_FALSE(core.live_attached());
    sess.close();
}

TEST_CASE("embed/live-shm: Caliper::Caliper open_local() -> Caliper::Embed attach(session) on macOS") {
    const fs::path scratch = fresh_scratch_dir("embed_live_shm");

    caliper::Session sess;
    caliper::LocalOptions lo;
    lo.session = "cpp-emb-" + std::to_string(static_cast<int>(getpid()));
    lo.script = "embed_shm_e2e";
    lo.data_dir = (scratch / "sess_data").string();
    lo.write_session_file = true;
    sess.open_local(lo);
    REQUIRE(sess.local_open());

    const int hm_w = 24, hm_h = 16;
    std::vector<float> hm = make_ramp_f32(hm_w, hm_h, -1.0f, 1.0f);
    caliper::ShowOptions show_opts;
    show_opts.cmap = "viridis";
    show_opts.rate_hz = 0.0;
    REQUIRE(sess.show(caliper::TensorView::from_vector(hm, {hm_h, hm_w}), "shm_hm", show_opts));
    REQUIRE(sess.series(4.0, "shm_loss"));
    REQUIRE(sess.series(2.0, "shm_loss"));
    REQUIRE(sess.series(1.0, "shm_loss"));

    caliper::embed::CoreOptions core_opts;
    core_opts.data_dir = (scratch / "core_data").string();
    caliper::embed::Core core(core_opts);
    if (!core.attach_offscreen(480, 360, 1.0f)) {
        handle_no_gpu("offscreen attach failed (live-shm): " + core.last_error());
        sess.close_local();
        return;
    }
    core.frame();
    const auto clear = core.read_pixels();
    REQUIRE_FALSE(clear.empty());

    REQUIRE_MESSAGE(core.attach(sess), core.last_error());
    REQUIRE(core.live_attached());

    for (;;) {
        core.frame();
        const auto loss = core.live_view_values("shm_loss");
        const auto hm_info = core.live_view_info("shm_hm");
        if (loss.size() >= 3 && hm_info && hm_info->width == hm_w && hm_info->height == hm_h) break;
        REQUIRE_MESSAGE(core.live_attached(), core.last_error());
    }

    const std::vector<float> loss = core.live_view_values("shm_loss");
    REQUIRE(loss.size() == 3u);
    CHECK(loss[0] == doctest::Approx(4.0f));
    CHECK(loss[1] == doctest::Approx(2.0f));
    CHECK(loss[2] == doctest::Approx(1.0f));

    const caliper::embed::RgbaImage hm_px = core.live_view_readback("shm_hm");
    REQUIRE_FALSE(hm_px.empty());
    CHECK(hm_px.width == hm_w);
    CHECK(hm_px.height == hm_h);
    CHECK(has_nonzero_rgb(hm_px));

    core.pump_frames(3);
    const caliper::embed::RgbaImage canvas = core.read_pixels();
    REQUIRE_FALSE(canvas.empty());
    CHECK(canvas.pixels != clear.pixels);

    core.detach();
    CHECK_FALSE(core.live_attached());

    // Also verify attach_pid + explicit poll() against the same local session file
    REQUIRE_MESSAGE(core.attach_pid(static_cast<int32_t>(getpid()), (scratch / "sess_data").string()),
                    core.last_error());
    REQUIRE(core.live_attached());
    // The local session publishes the heatmap and the loss series before attachment.
    int updated = 0;
    do {
        const int r = core.poll();
        REQUIRE_MESSAGE(r >= 0, core.last_error());
        updated += r;
        REQUIRE_MESSAGE(core.live_attached(), core.last_error());
    } while (core.live_view_count() < 2);
    CHECK(updated >= 2);
    CHECK(core.live_view_count() == 2);
    core.detach();
    CHECK_FALSE(core.live_attached());
    sess.close_local();
}

TEST_CASE("embed/window-hidden: CALIPER_CANVAS_WINDOW on hidden NSWindow with CPU and zero-copy MTLBuffer") {
    if (!caliper_test::metal_available()) {
        handle_no_gpu("no Metal device");
        return;
    }

    const fs::path scratch = fresh_scratch_dir("embed_hidden_window");

    // Declare window BEFORE Core so Core shuts down before NSView is destroyed.
    caliper_test::HiddenWindowMac win(480, 320);
    REQUIRE(win.native_view() != nullptr);
    REQUIRE(win.is_prohibited_and_invisible());

    caliper::embed::CoreOptions core_opts;
    core_opts.data_dir = (scratch / "data").string();
    caliper::embed::Core core(core_opts);
    if (!core.attach_window(win.native_view(), 480, 320, 1.0f)) {
        handle_no_gpu("window attach failed: " + core.last_error());
        return;
    }
    REQUIRE(core.canvas_attached());
    CHECK_FALSE(core.is_offscreen());
    CHECK(core.read_pixels().empty());  // offscreen-only canvas readback returns empty on window mode

    const int W = 48;
    const int H = 32;
    const std::vector<float> ramp = make_ramp_f32(W, H, 0.0f, 1.0f);
    const size_t data_bytes = ramp.size() * sizeof(float);

    // 1. CPU tensor via view_tensor
    caliper::embed::EmbedViewOptions vopts;
    vopts.cmap = "viridis";
    vopts.vmin = 0.0f;
    vopts.vmax = 1.0f;
    vopts.wait_gpu = true;
    const auto cpu_tv = caliper::TensorView::from_vector(ramp, {H, W});
    REQUIRE_MESSAGE(core.view_tensor("win_cpu_view", cpu_tv, vopts), core.last_error());

    // 2. Zero-copy MTLBuffer at nonzero byte offset (64) via view_tensor
    const size_t offset1 = 64u;
    std::vector<uint8_t> blob1(offset1 + data_bytes, 0xABu);
    std::memcpy(blob1.data() + offset1, ramp.data(), data_bytes);
    auto mtl_buf1 = caliper_test::make_metal_buffer(blob1.data(), blob1.size());
    REQUIRE(mtl_buf1.mtl_buffer != nullptr);
    const auto mtl_tv1 = caliper::TensorView::from_metal(
        mtl_buf1.mtl_buffer, offset1, caliper::DType::F32, {H, W}, {}, mtl_buf1.owner);
    REQUIRE_MESSAGE(core.view_tensor("win_mtl_view", mtl_tv1, vopts), core.last_error());

    // 3. CPU heatmap via show_heatmap
    caliper::embed::LiveApplyOptions lopts;
    lopts.cmap = "magma";
    lopts.vmin = 0.0f;
    lopts.vmax = 1.0f;
    lopts.wait_gpu = true;
    REQUIRE_MESSAGE(core.show_heatmap("win_cpu_live", cpu_tv, lopts), core.last_error());

    // 4. Zero-copy MTLBuffer at nonzero byte offset (128) via show_heatmap
    const size_t offset2 = 128u;
    std::vector<uint8_t> blob2(offset2 + data_bytes, 0xCDu);
    std::memcpy(blob2.data() + offset2, ramp.data(), data_bytes);
    auto mtl_buf2 = caliper_test::make_metal_buffer(blob2.data(), blob2.size());
    REQUIRE(mtl_buf2.mtl_buffer != nullptr);
    const auto mtl_tv2 = caliper::TensorView::from_metal(
        mtl_buf2.mtl_buffer, offset2, caliper::DType::F32, {H, W}, {}, mtl_buf2.owner);
    REQUIRE_MESSAGE(core.show_heatmap("win_mtl_live", mtl_tv2, lopts), core.last_error());

    // Pump frames on the hidden native window canvas
    core.pump_frames(3);
    CHECK(win.is_prohibited_and_invisible());

    // Verify view_info and view_readback (CPU vs zero-copy MTLBuffer byte-identical)
    auto cpu_vi = core.view_info("win_cpu_view");
    auto mtl_vi = core.view_info("win_mtl_view");
    REQUIRE(cpu_vi.has_value());
    REQUIRE(mtl_vi.has_value());
    CHECK(cpu_vi->width == W);
    CHECK(cpu_vi->height == H);
    CHECK(cpu_vi->imported == 0);
    CHECK(mtl_vi->width == W);
    CHECK(mtl_vi->height == H);
    CHECK(mtl_vi->imported == 1);
    CHECK(std::string(mtl_vi->path) == "compute-imported");

    const caliper::embed::RgbaImage cpu_px = core.view_readback("win_cpu_view");
    const caliper::embed::RgbaImage mtl_px = core.view_readback("win_mtl_view");
    REQUIRE_FALSE(cpu_px.empty());
    REQUIRE_FALSE(mtl_px.empty());
    CHECK(cpu_px.width == W);
    CHECK(cpu_px.height == H);
    CHECK(has_nonzero_rgb(cpu_px));
    CHECK(mtl_px.pixels == cpu_px.pixels);

    // Verify live_view_info and live_view_readback (CPU vs zero-copy MTLBuffer byte-identical)
    auto cpu_li = core.live_view_info("win_cpu_live");
    auto mtl_li = core.live_view_info("win_mtl_live");
    REQUIRE(cpu_li.has_value());
    REQUIRE(mtl_li.has_value());
    CHECK(cpu_li->width == W);
    CHECK(cpu_li->height == H);
    CHECK(cpu_li->imported == 0);
    CHECK(mtl_li->width == W);
    CHECK(mtl_li->height == H);
    CHECK(mtl_li->imported == 1);
    CHECK(std::string(mtl_li->path) == "compute-imported");

    const caliper::embed::RgbaImage cpu_lpx = core.live_view_readback("win_cpu_live");
    const caliper::embed::RgbaImage mtl_lpx = core.live_view_readback("win_mtl_live");
    REQUIRE_FALSE(cpu_lpx.empty());
    REQUIRE_FALSE(mtl_lpx.empty());
    CHECK(cpu_lpx.width == W);
    CHECK(cpu_lpx.height == H);
    CHECK(has_nonzero_rgb(cpu_lpx));
    CHECK(mtl_lpx.pixels == cpu_lpx.pixels);

    CHECK(win.is_prohibited_and_invisible());
}
