#include <doctest/doctest.h>

#include "../../../../../tests/support/headless_landing_ui.h"
#include "../../../../../tests/support/test_temp.h"
#include "app/pages/landing_screen.h"
#include "app/pages/tests/recent_support.h"
#include "runtime/live/live_attach.h"
#include "runtime/ui/control_press.h"

#include <caliper/live.h>
#include <caliper/live_net.h>

#include <chrono>
#include <fstream>
#include <memory>

#include <unistd.h>

namespace {

// A stream of this process, as caliper.serve() writes it on macOS (StreamFile in sdk/python/caliper/_net.py). The list
// drops a stream that is older than its process.
std::string write_stream(const std::filesystem::path& root, const std::string& session, int port) {
    char host[256] = {};
    REQUIRE(::gethostname(host, sizeof host - 1) == 0);
    const std::string link = "ws://127.0.0.1:" + std::to_string(port) + "/v3/stream?token=abcdefghijklmnopqrstuvwxyz012345";
    const auto file = root / "streams" / (session + ".json");
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file) << "{\"version\": 1, \"pid\": " << ::getpid() << ", \"host\": \"" << host << "\", \"session\": \""
                        << session << "\", \"script\": \"train.py\", \"start_unix_ms\": "
                        << std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::system_clock::now().time_since_epoch()).count()
                        << ", \"port\": " << port << ", \"stream_url\": \"" << link << "\", \"control\": true, \"views\": []}\n";
    std::filesystem::permissions(file, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
    return link;
}

}  // namespace

TEST_CASE("landing screen: while a row attaches, its button cancels and a double-click attaches the other row") {
    const auto root = caliper_test::unique_temp_path("session-rows");
    const std::map<std::string, std::string> links = {{"one", write_stream(root, "one", 50001)},
                                                      {"two", write_stream(root, "two", 50002)}};
    caliper_live::SessionList list(root.string());
    HeadlessLandingUi ui;
    LandingScreen landing;
    LandingScreen::Context ctx;
    ctx.renderer_name = "metal";
    ctx.sessions = &list;
    ctx.attach = [](const std::string&) {};
    std::vector<std::string> attached;
    int cancelled = 0;
    ctx.attach_url = [&](const std::string& link) {
        attached.push_back(link);
        landing.set_attaching(link, [&] { ++cancelled; });
    };
    const auto draw = [&] { landing.draw(ctx); };
    const auto rect = [&](const std::string& name) {
        std::array<float, 4> r{};
        REQUIRE_MESSAGE(landing.item_rect(name, r.data()), name);
        return r;
    };
    ui.frame(draw);
    ui.click_center(rect("section:sessions").data(), draw);
    REQUIRE(list.sessions().size() == 2);

    ui.double_click_center(rect("session-row:one").data(), draw);
    REQUIRE(attached == std::vector{links.at("one")});
    ui.double_click_center(rect("session-row:two").data(), draw);
    CHECK(attached == std::vector{links.at("one"), links.at("two")});
    CHECK(cancelled == 0);
    ui.click_center(rect("session:cancel").data(), draw);
    CHECK(cancelled == 1);
    ui.frame(draw);
    CHECK(landing.item_rect("session:attach", std::array<float, 4>{}.data()));
    std::filesystem::remove_all(root);
}

TEST_CASE("Landing dispatches the selected local session before the link once in the same frame") {
    TempDir data("attach-order");
    CaliperLiveClientDesc desc{};
    desc.struct_size = sizeof desc;
    desc.data_dir = data.path.c_str();
    desc.session = "local";
    std::unique_ptr<CaliperLiveClient, decltype(&caliper_live_client_close)> client(
        caliper_live_client_open(&desc), caliper_live_client_close);
    REQUIRE(client != nullptr);

    caliper_live::SessionList list(data.path.string());
    HeadlessLandingUi ui;
    LandingScreen landing;
    landing.show_section(LandingScreen::Section::sessions);
    const std::string link = "ws://localhost" CALIPER_NET_PATH "?session=" + data.path.filename().string();
    std::vector<std::string> calls;
    LandingScreen::Context ctx;
    ctx.sessions = &list;
    ctx.attach = [&](const std::string& session) {
        CHECK((session == desc.session));
        calls.push_back("session");
    };
    ctx.attach_url = [&](const std::string& request) {
        CHECK((request == link));
        calls.push_back("link");
    };
    const auto draw = [&] { landing.draw(ctx); };
    ui.frame(draw);
    caliper_ui::ControlPress press;
    press.offer("session:link");
    ui.frame(draw);
    REQUIRE(press.finish());
    ui.type(link.c_str(), draw);

    // Give Enter to the row and leave the text in the inactive field.
    float row[4];
    REQUIRE(landing.item_rect("session-row:local", row));
    ui.click_center(row, draw);
    REQUIRE_FALSE(ImGui::IsAnyItemActive());
    REQUIRE(calls.empty());

    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
    press.offer("session:attach-link");
    ui.frame(draw);
    REQUIRE(press.finish());
    REQUIRE(calls == std::vector<std::string>{"session", "link"});

    calls.clear();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
    ui.frame(draw);
    CHECK(calls.empty());
}
