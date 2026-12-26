// A named press on the Live bar and the corresponding blueprint control.
// The test owns the source and draws on one thread without a renderer.
#include "runtime/blueprint_runtime/blueprint_live_host.h"
#include "runtime/live/live_controls.h"
#include "runtime/ui/control_press.h"
#include "support/headless_landing_ui.h"

#include <caliper/live_net.h>
#include <doctest/doctest.h>

#include <utility>

namespace {

struct RunSource final : caliper_live::Source {
    caliper_live::Controls state;
    std::vector<std::string> requests;
    std::vector<caliper_live::ControlReply> replies;

    bool controls(caliper_live::Controls* out) override { *out = state; return true; }
    caliper_live::ControlAccess control_access() override { return {true, {}}; }
    uint32_t send_control(const std::string& op, const std::string&, const caliper_net::Json&,
                          uint32_t, std::string*) override {
        requests.push_back(op);
        return static_cast<uint32_t>(requests.size());
    }
    std::vector<caliper_live::ControlReply> take_control_replies() override {
        return std::exchange(replies, {});
    }

    std::string label() const override { return "run"; }
    std::string script() const override { return {}; }
    uint64_t start_unix_ms() const override { return 0; }
    int32_t producer_pid() const override { return 0; }
    bool producer_alive() override { return true; }
    bool sync(std::vector<caliper_live::SourceView>*) override { return false; }
    bool take(uint64_t, uint64_t, caliper_live::Snapshot*) override { return false; }
    void release_prev(uint64_t) override {}
    void unclaim(uint64_t) override {}
    void drew(uint64_t, uint64_t, uint64_t) override {}
    uint64_t producer_dropped(uint64_t) override { return 0; }
    void heartbeat() override {}
};

TEST_CASE("Live and blueprint controls name the resume request before and at a checkpoint") {
    RunSource source;
    SUBCASE("the pause waits for a checkpoint") { source.state.run_state = CALIPER_NET_RUN_PAUSING; }
    SUBCASE("the script waits at a checkpoint") { source.state.run_state = CALIPER_NET_RUN_PAUSED; }
    caliper_live::RunControls controls;
    controls.update(&source, 0);

    caliper_builder::blueprint::Control button;
    button.kind = caliper_builder::blueprint::ControlKind::button;
    button.bind = "run:pause";
    caliper_builder::RunState run;
    run.attached = run.control = true;
    run.state = controls.state().run_state;
    CHECK(caliper_host::blueprint_button_label(button, run) == "Resume");

    HeadlessLandingUi ui;
    caliper_live::ControlsLook look;
    std::string label;
    look.button = [&](const char* text, bool, const char*) {
        if (label.empty()) label = text;
        return ImGui::Button(text);
    };
    caliper_ui::ControlPress press;
    press.offer("resume");
    ui.frame([&] {
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Run");
        caliper_live::draw_run_bar(controls, look, ImGui::GetContentRegionAvail().x);
        ImGui::End();
    });
    CHECK(press.finish());
    CHECK(label == "Resume");
    REQUIRE(source.requests == std::vector<std::string>{CALIPER_NET_OP_RESUME});

    if (run.state == CALIPER_NET_RUN_PAUSING) {
        run.stop_pending = controls.stop_pending();
        const auto target = caliper_builder::blueprint::parse_control_target(button.bind);
        REQUIRE(target.has_value());
        CHECK(controls.notice().text == "Resume requested.");
        CHECK(controls.why_not(CALIPER_NET_OP_RESUME) == "Resume requested.");
        CHECK(caliper_host::blueprint_button_disabled_reason(*target, run) == "Resume requested.");
        auto& reply = source.replies.emplace_back();
        reply.request_id = 1;
        reply.status = CALIPER_NET_STATUS_OK;
        controls.update(&source, 0);
        CHECK(controls.notice().text == "Resumed.");
    }
}

}  // namespace
