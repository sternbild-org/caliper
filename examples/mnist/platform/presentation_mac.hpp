#pragma once
#include "window_mac.h"

namespace {
bool window_available() { return true; }

void show_embedding(caliper::embed::Core& core, const StepHookData& hook, const torch::Tensor& proj,
                    const torch::Tensor& probe_y_cpu) {
    auto emb_cpu = hook.probe->hidden.matmul(proj).to(torch::kCPU).to(torch::kFloat32).contiguous();
    auto lbl_f32 = probe_y_cpu.to(torch::kFloat32).contiguous();
    caliper::embed::LivePointsOptions popts;
    popts.points_dims = 3;
    popts.label_count = 10;
    popts.step = hook.step;
    core.show_points(
        "embedding",
        caliper::TensorView::from_cpu(emb_cpu.data_ptr<float>(), caliper::DType::F32,
                                      {emb_cpu.size(0), emb_cpu.size(1)}),
        caliper::TensorView::from_cpu(lbl_f32.data_ptr<float>(), caliper::DType::F32,
                                      {lbl_f32.size(0)}),
        popts);
}

bool wait_core_attached(caliper::embed::Core& core, const std::function<void()>& pump_ui,
                        const std::function<bool()>& should_stop = nullptr, double timeout_s = 15.0) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>((std::max)(0.0, timeout_s)));
    while (std::chrono::steady_clock::now() < deadline) {
        if (should_stop && should_stop()) return false;
        if (pump_ui) pump_ui();
        core.frame();
        const CaliperLiveStatus st = core.live_status();
        if (st.attached == 1 && caliper::default_session().attached() > 0) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

bool wait_core_views(caliper::embed::Core& core, const std::function<void()>& pump_ui,
                     const std::string& required_view, const std::string& act_view,
                     std::string* err_out = nullptr,
                     const std::function<bool()>& should_stop = nullptr,
                     double timeout_s = 15.0) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>((std::max)(0.0, timeout_s)));
    while (std::chrono::steady_clock::now() < deadline) {
        if (should_stop && should_stop()) return false;
        if (pump_ui) pump_ui();
        core.frame();
        const bool is_contact =
            required_view.empty() || required_view == "contact" || required_view == "sheet";
        bool have_req = false;
        if (is_contact) {
            const auto filt = core.live_view_info("conv1.filters");
            const auto act = core.live_view_info(act_view);
            const auto emb = core.live_view_info("embedding");
            have_req = filt.has_value() && filt->width > 0 && act.has_value() && act->width > 0 &&
                       emb.has_value() && emb->width > 0;
        } else {
            const auto rv = core.live_view_info(required_view);
            if (rv.has_value()) {
                if (rv->kind == CALIPER_LIVE_KIND_SERIES || rv->kind == CALIPER_LIVE_KIND_HISTOGRAM) {
                    if (err_out != nullptr) {
                        *err_out = "view '" + required_view + "' is not a texture-backed view";
                    }
                    return false;
                }
                have_req = rv->width > 0 && rv->height > 0;
            }
        }
        if (have_req && core.live_view_count() >= 5) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    if (err_out != nullptr && err_out->empty()) {
        *err_out = "timed out waiting " + std::to_string(static_cast<int>(timeout_s)) +
                   " s for live views to render";
    }
    return false;
}

caliper::embed::RgbaImage scale_nearest(const caliper::embed::RgbaImage& src, int target_h) {
    if (src.empty() || target_h <= 0) return {};
    const int scale = (std::max)(1, target_h / (std::max)(1, src.height));
    const int dst_w = src.width * scale;
    const int dst_h = src.height * scale;
    caliper::embed::RgbaImage out;
    out.width = dst_w;
    out.height = dst_h;
    out.pixels.resize(static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h) * 4u, 0u);
    for (int y = 0; y < dst_h; ++y) {
        const int sy = (std::min)(src.height - 1, y / scale);
        for (int x = 0; x < dst_w; ++x) {
            const int sx = (std::min)(src.width - 1, x / scale);
            const size_t si = (static_cast<size_t>(sy) * static_cast<size_t>(src.width) +
                               static_cast<size_t>(sx)) *
                              4u;
            const size_t di = (static_cast<size_t>(y) * static_cast<size_t>(dst_w) +
                               static_cast<size_t>(x)) *
                              4u;
            std::memcpy(&out.pixels[di], &src.pixels[si], 4u);
        }
    }
    return out;
}

caliper::embed::RgbaImage build_contact_sheet(const caliper::embed::Core& core,
                                              const std::string& act_view) {
    std::vector<caliper::embed::RgbaImage> panels;
    const auto filt = core.live_view_readback("conv1.filters");
    const auto act = core.live_view_readback(act_view);
    const auto emb = core.live_view_readback("embedding");

    int target_h = 156;
    if (!act.empty()) target_h = (std::max)(target_h, act.height);
    if (!emb.empty()) target_h = (std::max)(target_h, emb.height);

    if (!filt.empty()) panels.push_back(scale_nearest(filt, target_h));
    if (!act.empty()) panels.push_back(act.height < target_h ? scale_nearest(act, target_h) : act);
    if (!emb.empty()) panels.push_back(emb);
    if (panels.empty()) return {};

    constexpr int kPad = 12;
    int total_w = kPad;
    int max_h = 0;
    for (const auto& p : panels) {
        total_w += p.width + kPad;
        max_h = (std::max)(max_h, p.height);
    }
    const int total_h = max_h + 2 * kPad;

    caliper::embed::RgbaImage sheet;
    sheet.width = total_w;
    sheet.height = total_h;
    sheet.pixels.resize(static_cast<size_t>(total_w) * static_cast<size_t>(total_h) * 4u, 0u);
    for (size_t i = 0; i < sheet.pixels.size(); i += 4u) {
        sheet.pixels[i + 0u] = 18u;
        sheet.pixels[i + 1u] = 20u;
        sheet.pixels[i + 2u] = 24u;
        sheet.pixels[i + 3u] = 255u;
    }

    int cursor_x = kPad;
    for (const auto& p : panels) {
        const int y0 = kPad + (max_h - p.height) / 2;
        for (int y = 0; y < p.height; ++y) {
            const uint8_t* src_row = p.data() + static_cast<size_t>(y) * static_cast<size_t>(p.width) * 4u;
            uint8_t* dst_row =
                sheet.data() + (static_cast<size_t>(y0 + y) * static_cast<size_t>(total_w) +
                                static_cast<size_t>(cursor_x)) *
                                   4u;
            for (int x = 0; x < p.width; ++x) {
                const uint8_t* sp = src_row + static_cast<size_t>(x) * 4u;
                uint8_t* dp = dst_row + static_cast<size_t>(x) * 4u;
                const uint32_t a = sp[3];
                const uint32_t inv_a = 255u - a;
                dp[0] = static_cast<uint8_t>(
                    (static_cast<uint32_t>(sp[0]) * a + static_cast<uint32_t>(dp[0]) * inv_a) / 255u);
                dp[1] = static_cast<uint8_t>(
                    (static_cast<uint32_t>(sp[1]) * a + static_cast<uint32_t>(dp[1]) * inv_a) / 255u);
                dp[2] = static_cast<uint8_t>(
                    (static_cast<uint32_t>(sp[2]) * a + static_cast<uint32_t>(dp[2]) * inv_a) / 255u);
                dp[3] = 255u;
            }
        }
        cursor_x += p.width + kPad;
    }
    return sheet;
}

bool Presentation::run_attached(caliper::embed::Core& core, int& rc) {
    if (!core.attach(sess)) return false;
    if (!wait_core_attached(core, nullptr, nullptr, core_wait_s)) {
        std::cerr << "error: timed out waiting " << std::fixed << std::setprecision(0)
                  << core_wait_s
                  << " s for offscreen core to attach to live session\n";
        rc = 1;
    } else {
        train([&](const StepHookData&) { core.frame(); }, nullptr);
        std::string views_err;
        if (!wait_core_views(core, nullptr, "", probe_act_view, &views_err, nullptr,
                             core_wait_s)) {
            std::cerr << "error: offscreen live views not ready: " << views_err << "\n";
            rc = 1;
        }
    }
    return true;
}

int Presentation::run_window() {
    int rc = 0;
    TempDirGuard temp_guard;
    // Declare window BEFORE Core so Core shuts down before NSView is destroyed.
    mnist::EmbedWindowMac window(args.width, args.height, is_hidden, "caliper: mnist");
    if (is_hidden && !window.is_prohibited_and_invisible()) {
        std::cerr << "error: hidden window failed prohibited/invisible check\n";
        rc = 1;
    } else {
        caliper::embed::Core core(make_core_options(&temp_guard.dir));
        struct WindowCoreReset {
            mnist::EmbedWindowMac* win = nullptr;
            ~WindowCoreReset() {
                if (win != nullptr) win->set_core(nullptr);
            }
        } win_reset{&window};
        if (!core.attach_window(window.native_view(), window.physical_width(),
                                window.physical_height(), window.content_scale())) {
            const std::string err = core.last_error();
            std::cerr << "window attach failed: " << err << "\n";
            rc = is_no_gpu_error(err) ? 77 : 1;
        } else if (!core.attach(sess)) {
            std::cerr << "error: core.attach failed: " << core.last_error() << "\n";
            rc = 1;
        } else {
            window.set_core(&core);
            auto pump_ui = [&]() { window.pump_events(); };
            std::atomic<bool> stop_worker{false};
            auto check_stop = [&]() {
                return stop_worker.load(std::memory_order_acquire) || window.should_close();
            };
            if (!wait_core_attached(core, pump_ui, check_stop, core_wait_s)) {
                if (!window.should_close()) {
                    std::cerr << "error: timed out waiting " << std::fixed
                              << std::setprecision(0) << core_wait_s
                              << " s for window core to attach to live session\n";
                    rc = 1;
                }
            } else {
                // Run training on a worker thread so pausing never blocks AppKit event pumping.
                struct WorkerJoinGuard {
                    std::atomic<bool>* stop = nullptr;
                    std::thread* thread = nullptr;
                    ~WorkerJoinGuard() {
                        if (thread != nullptr && thread->joinable()) {
                            if (stop != nullptr) stop->store(true, std::memory_order_release);
                            caliper::resume();
                            thread->join();
                        }
                    }
                };
                std::atomic<bool> train_done{false};
                std::exception_ptr train_exc;
                std::thread worker;
                WorkerJoinGuard worker_guard{&stop_worker, &worker};
                worker = std::thread([&]() {
                    try {
                        train(nullptr, check_stop);
                    } catch (...) {
                        train_exc = std::current_exception();
                    }
                    train_done.store(true, std::memory_order_release);
                });
                while (!train_done.load(std::memory_order_acquire)) {
                    window.pump_events();
                    if (window.should_close()) {
                        stop_worker.store(true, std::memory_order_release);
                        caliper::resume();
                    }
                    core.frame();
                    std::this_thread::sleep_for(std::chrono::milliseconds(16));
                }
                worker.join();
                if (train_exc) {
                    std::rethrow_exception(train_exc);
                }

                if (!window.should_close()) {
                    std::string views_err;
                    if (!wait_core_views(core, pump_ui, args.view, probe_act_view, &views_err,
                                         check_stop, core_wait_s)) {
                        if (!window.should_close()) {
                            std::cerr << "error: window live views not ready: " << views_err
                                      << "\n";
                            rc = 1;
                        }
                    }
                }
                if (rc == 0 && !window.should_close()) {
                    for (int i = 0; i < 5; ++i) {
                        window.pump_events();
                        core.frame();
                    }
                }
                if (rc == 0 && !args.png.empty()) {
                    if (window.should_close()) {
                        std::cerr << "error: window closed before PNG capture\n";
                        rc = 1;
                    } else {
                        const fs::path png_path = fs::u8path(args.png);
                        if (png_path.has_parent_path()) {
                            std::error_code ec;
                            fs::create_directories(png_path.parent_path(), ec);
                        }
                        caliper::embed::RgbaImage img;
                        if (args.view == "contact" || args.view == "sheet") {
                            img = build_contact_sheet(core, probe_act_view);
                        } else {
                            img = core.live_view_readback(args.view);
                        }
                        if (img.empty()) {
                            std::cerr << "error: live_view_readback('" << args.view
                                      << "') returned empty image (" << core.last_error()
                                      << ")\n";
                            rc = 1;
                        } else if (!img.save_png(args.png)) {
                            std::cerr << "error: failed to save PNG '" << args.png << "'\n";
                            rc = 1;
                        }
                    }
                }
                if (rc == 0 && effective_linger > 0.0 && !window.should_close()) {
                    const auto deadline =
                        std::chrono::steady_clock::now() +
                        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                            std::chrono::duration<double>(effective_linger));
                    while (std::chrono::steady_clock::now() < deadline &&
                           !window.should_close()) {
                        window.pump_events();
                        core.frame();
                        std::this_thread::sleep_for(std::chrono::milliseconds(16));
                    }
                }
            }
            win_reset.win = nullptr;
            window.set_core(nullptr);
            core.detach();
        }
        core.shutdown();
    }
    return rc;
}
}  // namespace
