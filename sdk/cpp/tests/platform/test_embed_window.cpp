// Compare device tensors at two byte offsets with the same host data on a hidden canvas.
#include "embed_support.h"
#include "embed_window.h"

TEST_CASE("embed/window-hidden: CALIPER_CANVAS_WINDOW on a hidden window with CPU and zero-copy tensors") {
    if (!embed_test::device_available()) {
        handle_no_gpu("no GPU device");
        return;
    }

    const fs::path scratch = fresh_scratch_dir("embed_hidden_window");

    // Declare window BEFORE Core so Core shuts down before the window is destroyed.
    embed_test::HiddenWindow win(480, 320);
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

    // 2. Zero-copy device buffer at nonzero byte offset (64) via view_tensor
    const size_t offset1 = 64u;
    std::vector<uint8_t> blob1(offset1 + data_bytes, 0xABu);
    std::memcpy(blob1.data() + offset1, ramp.data(), data_bytes);
    const auto device_tv1 = embed_test::window_tensor(blob1, offset1, H, W);
    REQUIRE_MESSAGE(core.view_tensor("win_mtl_view", device_tv1, vopts), core.last_error());

    // 3. CPU heatmap via show_heatmap
    caliper::embed::LiveApplyOptions lopts;
    lopts.cmap = "magma";
    lopts.vmin = 0.0f;
    lopts.vmax = 1.0f;
    lopts.wait_gpu = true;
    REQUIRE_MESSAGE(core.show_heatmap("win_cpu_live", cpu_tv, lopts), core.last_error());

    // 4. Zero-copy device buffer at nonzero byte offset (128) via show_heatmap
    const size_t offset2 = 128u;
    std::vector<uint8_t> blob2(offset2 + data_bytes, 0xCDu);
    std::memcpy(blob2.data() + offset2, ramp.data(), data_bytes);
    const auto device_tv2 = embed_test::window_tensor(blob2, offset2, H, W);
    REQUIRE_MESSAGE(core.show_heatmap("win_mtl_live", device_tv2, lopts), core.last_error());

    // Pump frames on the hidden native window canvas
    core.pump_frames(3);
    CHECK(win.is_prohibited_and_invisible());

    // Verify view_info and view_readback (CPU vs zero-copy device buffer byte-identical)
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

    // Verify live_view_info and live_view_readback (CPU vs zero-copy device buffer byte-identical)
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
