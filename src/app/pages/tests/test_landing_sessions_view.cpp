// Exercise the link field with in-process input and no network connection.
#include "app/pages/landing_sessions_view.h"

#include "app/pages/landing_screen.h"
#include "runtime/live/live_attach.h"
#include "runtime/ui/control_press.h"
#include "recent_support.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <caliper/live_net.h>
#include <doctest/doctest.h>
#include <imgui.h>

#include <string>

TEST_CASE("Sessions keeps the query in the field and the request but omits it from status and diagnostics") {
    TempDir data("stream-input");
    caliper_live::SessionList list(data.path.string());
    HeadlessLandingUi ui;
    LandingScreen screen;
    screen.show_section(LandingScreen::Section::sessions);
    LandingScreen::Context ctx;
    ctx.sessions = &list;
    ctx.attach = [](const std::string&) { FAIL("No local session was selected"); };
    const std::string address = std::string("ws://127.0.0.1") + CALIPER_NET_PATH;
    const std::string query = data.path.filename().string();
    const std::string link = address + "?session=" + query;
    int requests = 0;
    ctx.attach_url = [&](const std::string& request) {
        // Compare booleans so a failed assertion cannot print the input.
        CHECK((request == link));
        ++requests;
        screen.set_attaching(request);
    };
    auto draw = [&] { screen.draw(ctx); };
    ui.frame(draw);
    caliper_ui::ControlPress press;
    press.offer("session:link");
    ui.frame(draw);
    REQUIRE(press.finish());
    ui.type(link.c_str(), draw);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
    ui.frame(draw);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
    ui.frame(draw);
    REQUIRE(requests == 1);
    CHECK((screen.status_event() == "Attaching to " + address));
    CHECK(screen.log_size() == 0);

    // The unavailable action reports the controls that the page offers.
    caliper_ui::ControlPress::Answer answer;
    do {
        press.offer("session:cancel");
        ui.frame(draw);
        answer = press.answer("landing", {});
        CHECK((answer.log.find(query) == std::string::npos));
        REQUIRE_FALSE(answer.pressed);
    } while (answer.error.empty());
    CHECK((answer.error.find(query) == std::string::npos));

    // The second press must submit the same text without another edit.
    screen.set_attaching({});
    press.offer("session:attach-link");
    ui.frame(draw);
    REQUIRE(press.finish());
    CHECK(requests == 2);
    CHECK(screen.log_size() == 0);
}
