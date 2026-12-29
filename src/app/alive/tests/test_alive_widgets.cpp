// An offscreen frame checks input to the status widgets and the launch overlay.

#include "app/alive/agent_presence.h"
#include "app/alive/alive_host.h"
#include "app/alive/alive_ui.h"
#include "app/alive/connection_pill.h"
#include "app/alive/freshness.h"
#include "app/alive/load_log.h"
#include "app/alive/reason_line.h"
#include "core/platform/device_query.h"
#include "core/session/program_host.h"
#include "runtime/ui/run_heartbeat.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/ui/window_bars.h"
#include "support/alive/host_frame.h"
#include "support/alive/log_files.h"
#include "support/alive/time_units.h"
#include <caliper/services/device_v1.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

using namespace caliper_alive;
using namespace alive_test;

namespace {

struct HeadlessImGuiHarness {
    ImGuiContext* prev = ImGui::GetCurrentContext();
    ImGuiContext* ctx = ImGui::CreateContext();
    std::vector<std::string> errors;

    HeadlessImGuiHarness() {
        ImGui::SetCurrentContext(ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(1280.0f, 800.0f);
        io.DeltaTime = 1.0f / 60.0f;

        ctx->ErrorCallback = [](ImGuiContext*, void* user, const char* msg) {
            auto* self = static_cast<HeadlessImGuiHarness*>(user);
            self->errors.emplace_back(msg ? msg : "unknown imgui error");
        };
        ctx->ErrorCallbackUserData = this;

        if (!sternbild::load_fonts(sternbild::default_font_paths())) {
            sternbild::load_fonts_from_memory(nullptr, 0, nullptr, 0);
        }
        sternbild::apply_style();
    }

    ~HeadlessImGuiHarness() {
        ctx->ErrorCallback = nullptr;
        ctx->ErrorCallbackUserData = nullptr;
        sternbild::load_fonts_from_memory(nullptr, 0, nullptr, 0);
        ImGui::DestroyContext(ctx);
        ImGui::SetCurrentContext(prev);
    }

    void frame(const std::function<void()>& draw,
               const std::function<void(ImGuiIO&)>& input = nullptr) {
        ImGuiIO& io = ImGui::GetIO();
        if (input) input(io);
        ImGui::NewFrame();
        draw();
        ImGui::Render();
        for (ImTextureData* tex : ImGui::GetPlatformIO().Textures) {
            if (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates) {
                tex->SetTexID(static_cast<ImTextureID>(static_cast<intptr_t>(1)));
                tex->SetStatus(ImTextureStatus_OK);
            } else if (tex->Status == ImTextureStatus_WantDestroy) {
                tex->SetTexID(ImTextureID_Invalid);
                tex->SetStatus(ImTextureStatus_Destroyed);
            }
        }
    }
};

}  // namespace

TEST_CASE("alive ui: renders all eight widgets headlessly with floating Details, clickable status bar, and zero errors") {
    HeadlessImGuiHarness ui;

    HeartbeatSnapshot hb;
    hb.run_state = "running";
    hb.has_step = true;
    hb.step = 148;
    hb.rate = 42.3;
    hb.pulse = 0.75f;
    hb.summary_text = "running \xC2\xB7 step 148 \xC2\xB7 42.3 steps/s";

    FreshnessTracker fresh_tracker;
    const std::int64_t wall_now = 1'765'000'100LL * kNsPerSec;
    fresh_tracker.observe_stamp("caught_up", ViewStamp{148, wall_now}, wall_now);
    fresh_tracker.observe_stamp("behind_view", ViewStamp{90, wall_now - 24 * kNsPerSec}, wall_now);
    const FreshnessRunContext run_148{true, false, 148};
    const ViewFreshness fresh_ok = fresh_tracker.evaluate("caught_up", wall_now, run_148);
    const ViewFreshness fresh_behind = fresh_tracker.evaluate("behind_view", wall_now, run_148);

    AgentPresenceSnapshot presence;
    presence.kind = AgentActivityKind::waiting_approval;
    presence.agent_title = "Caliper Builder";
    presence.active_target = "run.start";
    presence.text = describe_agent_action_plain("run.start", "", true);
    presence.active = true;
    presence.attention_needed = true;

    ConnectionInput conn_in;
    conn_in.device_name = "NVIDIA GB10";
    conn_in.backend_name = "CUDA";
    conn_in.attached = true;
    conn_in.is_network_stream = true;
    conn_in.producer_alive = true;
    const ConnectionPillModel pill = evaluate_connection_pill(conn_in);

    LaunchLog log;
    log.note_launch_started(10'000'000'000LL, "MPS");
    log.ingest_tsv_line("launch.python\tready\t10000000000\t10150000000\t-1\t1\t1");
    log.ingest_tsv_line("launch.torch_import.begin\tfirst_launch=1\t10150000000\t10150000000\t-1\t1\t1");
    const std::int64_t now_ns = 14'950'000'000LL;

    ReasonLineInput r_in;
    r_in.total_pieces = 8;
    r_in.compiled_pieces = 3;
    const ViewGateStatus covered_gate = evaluate_view_reason(r_in);

    ReasonLineInput r_indet;
    r_indet.starting_python = true;
    const ViewGateStatus indet_gate = evaluate_view_reason(r_indet);

    ReasonLineInput r_ready;
    r_ready.total_pieces = 3;
    r_ready.compiled_pieces = 3;
    const ViewGateStatus ready_gate = evaluate_view_reason(r_ready);

    ImRect r_hb, r_fresh_hdr, r_fresh_inline, r_tab1, r_tab2, r_pres, r_pill;
    ImRect r_log_bar, r_details_btn, r_close_btn, r_cover, r_indet_cover, r_ready_cover;
    bool tab_clicked = false;
    bool hb_clicked = false;

    auto draw_all = [&]() {
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(1280.0f, 800.0f));
        ImGui::Begin("##alive_headless_test", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);

        r_hb = draw_status_heartbeat(hb, &hb_clicked, log.has_launch());
        r_fresh_inline = draw_view_freshness_inline(fresh_ok);
        r_fresh_hdr = draw_view_freshness_in_header(ImGui::GetWindowDrawList(),
                                                    ImRect(ImVec2(400.0f, 10.0f), ImVec2(900.0f, 34.0f)),
                                                    fresh_behind);
        r_tab1 = draw_instrument_tab_item("tab_occ", "Digit Occlusion", false, {true, false}, "", &tab_clicked);
        ImGui::SameLine(0.0f, 0.0f);
        r_tab2 = draw_instrument_tab_item("tab_str", "Stroke Evidence", false, {false, true},
                                          "3 snapshots lost on Stroke Grid (step 142)");
        r_pres = caliper_ui::draw_status_plate(agent_status(presence));
        r_pill = caliper_ui::draw_status_plate(connection_status(pill));
        r_log_bar = draw_launch_log(log, now_ns, 640.0f, &r_details_btn, &r_close_btn);

        r_cover = draw_view_loading_cover(ImRect(ImVec2(20.0f, 420.0f), ImVec2(420.0f, 700.0f)),
                                          covered_gate, "Class Separation");
        r_indet_cover = draw_view_loading_cover(ImRect(ImVec2(440.0f, 420.0f), ImVec2(840.0f, 700.0f)),
                                                indet_gate, "Digit Occlusion", 0.4);
        r_ready_cover = draw_view_loading_cover(ImRect(ImVec2(860.0f, 420.0f), ImVec2(1260.0f, 700.0f)),
                                                ready_gate, "Training Loss");

        ImGui::End();
    };

    // Frame 1: settle layout and verify every widget reports positive bounds.
    ui.frame(draw_all);
    CHECK(r_hb.GetWidth() > 0.0f);
    CHECK(r_hb.GetHeight() > 0.0f);
    CHECK(r_fresh_inline.GetWidth() > 0.0f);
    CHECK(r_fresh_hdr.GetWidth() > 0.0f);
    CHECK(r_tab1.GetWidth() > 0.0f);
    CHECK(r_tab2.GetWidth() > 0.0f);
    CHECK(r_pres.GetWidth() > 0.0f);
    CHECK(r_pill.GetWidth() > 0.0f);
    CHECK(r_log_bar.GetWidth() == doctest::Approx(640.0f));
    CHECK(r_details_btn.GetWidth() > 0.0f);
    CHECK(r_details_btn.GetHeight() > 0.0f);
    // Name-only "Details" button must stay compact (no shortcut key prefix such as "⌘L Details" or "F3 Details").
    CHECK(r_details_btn.GetWidth() < 90.0f);
    CHECK(r_cover.GetWidth() == doctest::Approx(400.0f));
    CHECK(r_indet_cover.GetWidth() == doctest::Approx(400.0f));
    CHECK(r_ready_cover.GetWidth() == doctest::Approx(0.0f));
    CHECK_FALSE(log.details_open());
    CHECK_FALSE(tab_clicked);
    CHECK_FALSE(hb_clicked);

    // Clicking the name-only "Details" button opens the floating drop-down WITHOUT changing r_log_bar height!
    const float closed_height = r_log_bar.GetHeight();
    const ImVec2 click_pt = r_details_btn.GetCenter();
    ui.frame(draw_all, [&](ImGuiIO& io) {
        io.AddMousePosEvent(click_pt.x, click_pt.y);
    });
    ui.frame(draw_all, [&](ImGuiIO& io) {
        io.AddMousePosEvent(click_pt.x, click_pt.y);
        io.AddMouseButtonEvent(0, true);
    });
    ui.frame(draw_all, [&](ImGuiIO& io) {
        io.AddMousePosEvent(click_pt.x, click_pt.y);
        io.AddMouseButtonEvent(0, false);
    });
    CHECK(log.details_open());

    ui.frame(draw_all);
    // Views below never move or resize when Details opens because the bar reserves only 1 line.
    CHECK(r_log_bar.GetHeight() == doctest::Approx(closed_height));
    CHECK(r_close_btn.GetWidth() > 0.0f);
    CHECK(r_close_btn.GetWidth() < 80.0f);

    // Clicking the name-only "Close" button in the floating drop-down closes Details.
    const ImVec2 close_pt = r_close_btn.GetCenter();
    ui.frame(draw_all, [&](ImGuiIO& io) {
        io.AddMousePosEvent(close_pt.x, close_pt.y);
    });
    ui.frame(draw_all, [&](ImGuiIO& io) {
        io.AddMousePosEvent(close_pt.x, close_pt.y);
        io.AddMouseButtonEvent(0, true);
    });
    ui.frame(draw_all, [&](ImGuiIO& io) {
        io.AddMousePosEvent(close_pt.x, close_pt.y);
        io.AddMouseButtonEvent(0, false);
    });
    CHECK_FALSE(log.details_open());

    // Clicking the status-bar run state fires out_clicked so the finished launch log stays reachable.
    const ImVec2 hb_pt = r_hb.GetCenter();
    ui.frame(draw_all, [&](ImGuiIO& io) {
        io.AddMousePosEvent(hb_pt.x, hb_pt.y);
    });
    ui.frame(draw_all, [&](ImGuiIO& io) {
        io.AddMousePosEvent(hb_pt.x, hb_pt.y);
        io.AddMouseButtonEvent(0, true);
    });
    ui.frame(draw_all, [&](ImGuiIO& io) {
        io.AddMousePosEvent(hb_pt.x, hb_pt.y);
        io.AddMouseButtonEvent(0, false);
    });
    CHECK(hb_clicked);

    // Clicking an instrument tab fires its clicked output.
    const ImVec2 tab_pt = r_tab1.GetCenter();
    ui.frame(draw_all, [&](ImGuiIO& io) {
        io.AddMousePosEvent(tab_pt.x, tab_pt.y);
    });
    ui.frame(draw_all, [&](ImGuiIO& io) {
        io.AddMousePosEvent(tab_pt.x, tab_pt.y);
        io.AddMouseButtonEvent(0, true);
    });
    ui.frame(draw_all, [&](ImGuiIO& io) {
        io.AddMousePosEvent(tab_pt.x, tab_pt.y);
        io.AddMouseButtonEvent(0, false);
    });
    CHECK(tab_clicked);

    // Test draw_launch_log_overlay after first step dismissed the content bar and status bar reopens Details.
    log.note_first_step_arrived(16'000'000'000LL);
    CHECK(log.content_bar_dismissed());
    CHECK_FALSE(log.should_show_content_bar());
    log.toggle_details();
    CHECK(log.should_show_details_dropdown());
    ImRect overlay_bb, ov_details_btn, ov_close_btn;
    auto draw_overlay_only = [&]() {
        overlay_bb = draw_launch_log_overlay(ImRect(ImVec2(0.0f, 48.0f), ImVec2(1280.0f, 770.0f)),
                                             log, 16'000'000'000LL, 1.0f, &ov_details_btn, &ov_close_btn);
    };
    ui.frame(draw_overlay_only);
    CHECK(overlay_bb.GetWidth() > 0.0f);
    CHECK(overlay_bb.GetHeight() > 0.0f);
    CHECK(ov_details_btn.GetWidth() == doctest::Approx(0.0f));
    CHECK(ov_close_btn.GetWidth() > 0.0f);

    const ImVec2 ov_close_pt = ov_close_btn.GetCenter();
    ui.frame(draw_overlay_only, [&](ImGuiIO& io) {
        io.AddMousePosEvent(ov_close_pt.x, ov_close_pt.y);
    });
    ui.frame(draw_overlay_only, [&](ImGuiIO& io) {
        io.AddMousePosEvent(ov_close_pt.x, ov_close_pt.y);
        io.AddMouseButtonEvent(0, true);
    });
    ui.frame(draw_overlay_only, [&](ImGuiIO& io) {
        io.AddMousePosEvent(ov_close_pt.x, ov_close_pt.y);
        io.AddMouseButtonEvent(0, false);
    });
    CHECK_FALSE(log.details_open());
    CHECK_FALSE(log.should_show_details_dropdown());

    // AgentActivityKind::none renders nothing (empty ImRect).
    ImRect r_none_pres;
    ui.frame([&]() {
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(400.0f, 200.0f));
        ImGui::Begin("##alive_none_test", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        r_none_pres = caliper_ui::draw_status_plate(agent_status(AgentPresenceSnapshot{}));
        ImGui::End();
    });
    CHECK(r_none_pres.GetWidth() == doctest::Approx(0.0f));

    // Zero ImGui errors across all rendered frames.
    CHECK(ui.errors.empty());
}

TEST_CASE("AliveHost: static GPU programs, build-mode overlay suppression, and workspace switch") {
    AliveHost& host = alive_host();
    host.reset();

    caliper_host::DeviceInfo mac_dev;
    mac_dev.kind = CALIPER_DEV_METAL;
    mac_dev.name = "Apple M4 Max";

    caliper_builder::ProgramStatus p_wait;
    p_wait.id = "glow_wait";
    p_wait.state = "waiting";

    caliper_builder::ProgramStatus p_comp;
    p_comp.id = "glow_comp";
    p_comp.state = "compiled";

    caliper_builder::ProgramStatus p_run;
    p_run.id = "glow_run";
    p_run.state = "running";

    // 1. Offline/static workspace with WGSL programs never starts a launch log.
    AliveHostFrameInput static_in;
    static_in.steady_now_ns = 10 * kNsPerSec;
    static_in.wall_now_ns = 1'765'000'000LL * kNsPerSec;
    static_in.renderer_name = "metal";
    static_in.device = &mac_dev;
    static_in.workspace_dir = "/tmp/ws-static-initial";
    static_in.attached = false;
    static_in.program_statuses = {p_wait, p_comp, p_run};
    turn(host, static_in);

    CHECK_FALSE(host.launch_log().has_launch());
    CHECK_FALSE(host.launch_log().should_show_content_bar());
    CHECK(host.heartbeat().run_state == "idle");
    CHECK(host.connection().state == ConnectionRouteState::disconnected);
    CHECK(host.connection().route_short == "offline");

    // 2. Active local launch: build_mode=true suppresses draw_launch_log_overlay completely;
    // build_mode=false renders the launch bar and registers alive:launch-details.
    HeadlessImGuiHarness ui;
    const ImRect work_area(ImVec2(0.0f, 48.0f), ImVec2(1280.0f, 770.0f));

    AliveHostFrameInput run_in;
    run_in.steady_now_ns = 20 * kNsPerSec;
    run_in.wall_now_ns = static_in.wall_now_ns + 10 * kNsPerSec;
    run_in.renderer_name = "metal";
    run_in.device = &mac_dev;
    run_in.workspace_dir = "/tmp/ws-launched";
    run_in.build_mode = true;
    run_in.app_launch_owns_managed_run = true;
    run_in.managed_run_id = "run-static-gpu-1";
    run_in.managed_run_state = "starting";
    run_in.attached = true;
    run_in.live_pending = true;
    run_in.producer_alive = false;
    run_in.program_statuses = {p_comp};
    turn(host, run_in);

    REQUIRE(host.launch_log().has_launch());
    REQUIRE(host.launch_log().should_show_content_bar());
    CHECK(host.launch_log().stage(LaunchStageKey::gpu_programs).state == LaunchStageState::done);
    CHECK(host.launch_log().stage(LaunchStageKey::gpu_programs).detail == "1 program");

    std::map<std::string, ImRect> build_items;
    ui.frame([&]() {
        host.draw_launch_log_overlay(work_area, &build_items);
    });
    CHECK(build_items.empty());
    CHECK(build_items.count("alive:launch-details") == 0);
    REQUIRE(ImGui::GetDrawData() != nullptr);
    CHECK(ImGui::GetDrawData()->TotalVtxCount == 0);

    run_in.steady_now_ns = 21 * kNsPerSec;
    run_in.wall_now_ns += 1 * kNsPerSec;
    run_in.build_mode = false;
    turn(host, run_in);

    std::map<std::string, ImRect> live_items;
    ui.frame([&]() {
        host.draw_launch_log_overlay(work_area, &live_items);
    });
    REQUIRE(live_items.count("alive:launch-details") == 1);
    const ImRect& details_bb = live_items.at("alive:launch-details");
    CHECK(details_bb.GetWidth() > 0.0f);
    CHECK(details_bb.GetHeight() > 0.0f);
    REQUIRE(ImGui::GetDrawData() != nullptr);
    CHECK(ImGui::GetDrawData()->TotalVtxCount > 0);

    run_in.steady_now_ns = 22 * kNsPerSec;
    run_in.wall_now_ns += 1 * kNsPerSec;
    run_in.build_mode = true;
    turn(host, run_in);

    std::map<std::string, ImRect> build_items_again;
    ui.frame([&]() {
        host.draw_launch_log_overlay(work_area, &build_items_again);
    });
    CHECK(build_items_again.empty());
    CHECK(build_items_again.count("alive:launch-details") == 0);
    REQUIRE(ImGui::GetDrawData() != nullptr);
    CHECK(ImGui::GetDrawData()->TotalVtxCount == 0);

    // 3. After first step completes the launch log, adding a "waiting" WGSL program does not
    // mutate the finished gpu_programs stage or make complete() false.
    run_in.steady_now_ns = 23 * kNsPerSec;
    run_in.wall_now_ns += 1 * kNsPerSec;
    run_in.build_mode = false;
    run_in.app_launch_owns_managed_run = false;
    run_in.managed_run_state = "running";
    run_in.live_pending = false;
    run_in.producer_alive = true;
    run_in.live_run_state = "running";
    run_in.attached_managed_run_id = run_in.managed_run_id;
    run_in.live_step = 0;
    turn(host, run_in);
    CHECK_FALSE(host.launch_log().first_step_arrived());
    run_in.live_step = 1;
    run_in.live_views = {ObservedLiveView{"loss", 1, 1, 0, std::nullopt}};
    turn(host, run_in);

    REQUIRE(host.launch_log().first_step_arrived());
    REQUIRE(host.launch_log().complete());
    CHECK_FALSE(host.launch_log().should_show_content_bar());
    const LaunchStageEntry finished_gpu_stage = host.launch_log().stage(LaunchStageKey::gpu_programs);
    CHECK(finished_gpu_stage.state == LaunchStageState::done);
    CHECK(finished_gpu_stage.detail == "1 program");

    run_in.steady_now_ns = 25 * kNsPerSec;
    run_in.wall_now_ns += 2 * kNsPerSec;
    run_in.live_step = 2;
    run_in.live_views = {ObservedLiveView{"loss", 2, 2, 0, std::nullopt}};
    run_in.program_statuses = {p_comp, p_wait};
    turn(host, run_in);

    CHECK(host.launch_log().first_step_arrived());
    CHECK(host.launch_log().complete());
    CHECK_FALSE(host.launch_log().should_show_content_bar());
    const LaunchStageEntry post_gpu_stage = host.launch_log().stage(LaunchStageKey::gpu_programs);
    CHECK(post_gpu_stage.state == finished_gpu_stage.state);
    CHECK(post_gpu_stage.detail == finished_gpu_stage.detail);
    CHECK(post_gpu_stage.start_ns == finished_gpu_stage.start_ns);
    CHECK(post_gpu_stage.end_ns == finished_gpu_stage.end_ns);

    // 4. Switching workspace_dir from "/tmp/ws-launched" (completed launch) to "/tmp/ws-static"
    // (unattached, no launch, non-empty program_statuses) resets launch_log().has_launch().
    AliveHostFrameInput switch_in;
    switch_in.steady_now_ns = 30 * kNsPerSec;
    switch_in.wall_now_ns = run_in.wall_now_ns + 5 * kNsPerSec;
    switch_in.renderer_name = "metal";
    switch_in.device = &mac_dev;
    switch_in.workspace_dir = "/tmp/ws-static";
    switch_in.attached = false;
    switch_in.program_statuses = {p_wait, p_comp};
    turn(host, switch_in);

    CHECK_FALSE(host.launch_log().has_launch());
    CHECK_FALSE(host.launch_log().should_show_content_bar());
    CHECK(host.heartbeat().run_state == "idle");
    CHECK(host.connection().state == ConnectionRouteState::disconnected);
    CHECK(host.connection().route_short == "offline");

    CHECK(ui.errors.empty());
    host.reset();
}

TEST_CASE("AliveHost: launch.tsv freezes after first step and mid-frame set_host_build_mode sync") {
    AliveHost& host = alive_host();
    host.reset();

    caliper_host::DeviceInfo mac_dev;
    mac_dev.kind = CALIPER_DEV_METAL;
    mac_dev.name = "Apple M4 Max";

    const fs::path tmp = fresh_test_dir("alive-host-launch-tsv-freeze");
    const fs::path launch_tsv = tmp / "launch.tsv";

    // 1. Same-chunk and subsequent-poll launch.tsv immutability after launch.first_step.
    // Launch spans 10.0 s .. 15.0 s (5.0 s total); post-step rows arrive +300 s later
    // inside the very same initial chunk with new WGSL program IDs.
    const std::string initial_tsv =
        "launch.python\tready\t10000000000\t10500000000\t-1\t700\t1\n"
        "launch.device_warmup\tmps\t11000000000\t12500000000\t-1\t700\t1\n"
        "run.compile\tprog_initial\t13000000000\t13500000000\t-1\t700\t1\n"
        "run.install\tprog_initial\t13500000000\t14000000000\t-1\t700\t1\n"
        "launch.first_step\tstep=1\t14500000000\t15000000000\t1\t700\t1\n"
        "run.warmup\tmps\t315000000000\t315500000000\t42\t700\t1\n"
        "run.compile\tprog_late_a\t315500000000\t316000000000\t42\t700\t1\n"
        "run.install\tprog_late_a\t316000000000\t316500000000\t42\t700\t1\n"
        "run.inventory\tprog_late_a,prog_late_b\t316500000000\t317000000000\t42\t700\t1\n";
    write_bytes(launch_tsv, initial_tsv);

    AliveHostFrameInput tsv_in;
    tsv_in.steady_now_ns = 15 * kNsPerSec;
    tsv_in.wall_now_ns = 1'765'000'000LL * kNsPerSec;
    tsv_in.renderer_name = "metal";
    tsv_in.device = &mac_dev;
    tsv_in.workspace_dir = (tmp / "ws-tsv").u8string();
    tsv_in.managed_run_id = "run-tsv-freeze-1";
    tsv_in.managed_run_state = "running";
    tsv_in.load_log_path = launch_tsv.u8string();
    tsv_in.attached = true;
    tsv_in.producer_alive = true;
    tsv_in.live_run_state = "running";
    tsv_in.live_step = 1;
    tsv_in.live_views = {ObservedLiveView{"loss", 1, 1, 0, std::nullopt}};
    turn(host, tsv_in);

    REQUIRE(host.launch_log().has_launch());
    REQUIRE(host.launch_log().first_step_arrived());
    REQUIRE(host.launch_log().complete());
    CHECK_FALSE(host.launch_log().should_show_content_bar());
    CHECK(host.launch_log().launch_start_ns() == 10'000'000'000LL);
    CHECK(host.launch_log().total_elapsed_seconds(320 * kNsPerSec) == doctest::Approx(5.0));
    CHECK(host.launch_log().one_line_summary(320 * kNsPerSec) == "First step ready \xC2\xB7 5.0 s");

    const LaunchStageEntry& warmup_s1 = host.launch_log().stage(LaunchStageKey::device_warmup);
    CHECK(warmup_s1.state == LaunchStageState::done);
    CHECK(warmup_s1.detail.empty());
    CHECK(warmup_s1.start_ns == 11'000'000'000LL);
    CHECK(warmup_s1.end_ns == 12'500'000'000LL);

    const LaunchStageEntry& gpu_s1 = host.launch_log().stage(LaunchStageKey::gpu_programs);
    CHECK(gpu_s1.state == LaunchStageState::done);
    CHECK(gpu_s1.detail == "1 program");
    CHECK(gpu_s1.start_ns == 13'000'000'000LL);
    CHECK(gpu_s1.end_ns == 14'000'000'000LL);

    const LaunchStageEntry& first_step_s1 = host.launch_log().stage(LaunchStageKey::first_step);
    CHECK(first_step_s1.state == LaunchStageState::done);
    CHECK(first_step_s1.detail == "step 1");
    CHECK(first_step_s1.start_ns == 14'500'000'000LL);
    CHECK(first_step_s1.end_ns == 15'000'000'000LL);

    const auto frozen_stages = host.launch_log().stages();
    const std::uint64_t frozen_offset = host.launch_log().file_offset();
    CHECK(frozen_offset == initial_tsv.size());

    // Append additional post-step rows and run a subsequent AliveHost::sync frame.
    append_bytes(launch_tsv,
                 "run.warmup\tmps\t615000000000\t615500000000\t99\t700\t1\n"
                 "run.compile\tprog_late_c\t615500000000\t616000000000\t99\t700\t1\n"
                 "run.install\tprog_late_c\t616000000000\t616500000000\t99\t700\t1\n"
                 "run.inventory\tprog_late_c,prog_late_d\t616500000000\t617000000000\t99\t700\t1\n");

    tsv_in.steady_now_ns = 620 * kNsPerSec;
    tsv_in.wall_now_ns += 605 * kNsPerSec;
    tsv_in.live_step = 99;
    tsv_in.live_views = {ObservedLiveView{"loss", 99, 99, 0, std::nullopt}};
    turn(host, tsv_in);

    // AliveHost::sync must not poll launch.tsv again once first_step_arrived() is true.
    CHECK(host.launch_log().file_offset() == frozen_offset);
    CHECK(host.launch_log().launch_start_ns() == 10'000'000'000LL);
    CHECK(host.launch_log().total_elapsed_seconds(620 * kNsPerSec) == doctest::Approx(5.0));
    CHECK(host.launch_log().one_line_summary(620 * kNsPerSec) == "First step ready \xC2\xB7 5.0 s");
    for (std::size_t i = 0; i < LaunchLog::kStageCount; ++i) {
        CHECK(host.launch_log().stages()[i].state == frozen_stages[i].state);
        CHECK(host.launch_log().stages()[i].label == frozen_stages[i].label);
        CHECK(host.launch_log().stages()[i].detail == frozen_stages[i].detail);
        CHECK(host.launch_log().stages()[i].start_ns == frozen_stages[i].start_ns);
        CHECK(host.launch_log().stages()[i].end_ns == frozen_stages[i].end_ns);
    }

    // Direct ingest_tsv_line after first_step_arrived still returns true for well-formed 7-column rows
    // without mutating launch_start_ns or any stage.
    CHECK(host.launch_log().ingest_tsv_line("run.compile\tprog_late_e\t5000000000\t5500000000\t100\t700\t1"));
    CHECK(host.launch_log().launch_start_ns() == 10'000'000'000LL);
    CHECK(host.launch_log().total_elapsed_seconds(620 * kNsPerSec) == doctest::Approx(5.0));
    for (std::size_t i = 0; i < LaunchLog::kStageCount; ++i) {
        CHECK(host.launch_log().stages()[i].state == frozen_stages[i].state);
        CHECK(host.launch_log().stages()[i].label == frozen_stages[i].label);
        CHECK(host.launch_log().stages()[i].detail == frozen_stages[i].detail);
        CHECK(host.launch_log().stages()[i].start_ns == frozen_stages[i].start_ns);
        CHECK(host.launch_log().stages()[i].end_ns == frozen_stages[i].end_ns);
    }

    // 2. Mid-frame set_host_build_mode(true/false) after AliveHost::sync (bar:build click in BlueprintPage::draw).
    host.reset();
    HeadlessImGuiHarness ui;
    const ImRect work_area(ImVec2(0.0f, 48.0f), ImVec2(1280.0f, 770.0f));

    AliveHostFrameInput build_in;
    build_in.steady_now_ns = 20 * kNsPerSec;
    build_in.wall_now_ns = 1'765'000'020LL * kNsPerSec;
    build_in.renderer_name = "metal";
    build_in.device = &mac_dev;
    build_in.workspace_dir = (tmp / "ws-midframe").u8string();
    build_in.build_mode = false;
    build_in.managed_run_id = "run-midframe-build-1";
    build_in.managed_run_state = "starting";
    build_in.attached = true;
    build_in.live_pending = true;
    build_in.producer_alive = false;
    turn(host, build_in);

    REQUIRE(host.launch_log().has_launch());
    REQUIRE(host.launch_log().should_show_content_bar());
    CHECK_FALSE(host.build_mode());

    // Enter Build Mode mid-frame after AliveHost::sync: zero vertices and zero alive:launch-details items.
    set_host_build_mode(true);
    CHECK(host.build_mode());
    std::map<std::string, ImRect> enter_build_items;
    ui.frame([&]() {
        draw_host_launch_log_overlay(work_area, &enter_build_items);
    });
    CHECK(enter_build_items.empty());
    CHECK(enter_build_items.count("alive:launch-details") == 0);
    REQUIRE(ImGui::GetDrawData() != nullptr);
    CHECK(ImGui::GetDrawData()->TotalVtxCount == 0);

    // Sync with build_mode=true, then exit Build Mode mid-frame: immediate same-frame overlay restoration.
    build_in.steady_now_ns = 21 * kNsPerSec;
    build_in.wall_now_ns += 1 * kNsPerSec;
    build_in.build_mode = true;
    turn(host, build_in);
    CHECK(host.build_mode());

    set_host_build_mode(false);
    CHECK_FALSE(host.build_mode());
    std::map<std::string, ImRect> exit_build_items;
    ui.frame([&]() {
        draw_host_launch_log_overlay(work_area, &exit_build_items);
    });
    REQUIRE(exit_build_items.count("alive:launch-details") == 1);
    const ImRect& restored_bb = exit_build_items.at("alive:launch-details");
    CHECK(restored_bb.GetWidth() > 0.0f);
    CHECK(restored_bb.GetHeight() > 0.0f);
    REQUIRE(ImGui::GetDrawData() != nullptr);
    CHECK(ImGui::GetDrawData()->TotalVtxCount > 0);

    CHECK(ui.errors.empty());
    host.reset();

    std::error_code ec;
    fs::remove_all(tmp, ec);
}
