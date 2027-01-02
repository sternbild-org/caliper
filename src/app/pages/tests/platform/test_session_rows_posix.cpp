// Check the actions that the start screen dispatches after a list update.
#include "app/pages/landing_screen.h"
#include "app/pages/tests/recent_support.h"
#include "compute/live/process_fd.h"
#include "protocol/net/json.h"
#include "runtime/live/live_attach.h"
#include "runtime/ui/control_press.h"
#include "support/headless_landing_ui.h"
#include "support/stream_file.h"

#include <caliper/live.h>
#include <caliper/live_net.h>
#include <doctest/doctest.h>
#include <imgui.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

namespace {

// Publish the same private record as a local producer. The descriptor holds its owner lock on Linux.
struct ListedStream {
    std::filesystem::path file;
    caliper_live::ProcessFd owner;
    std::string link;

    ListedStream(const TempDir& data, const std::string& name) : file(data.path / "streams" / (name + ".json")) {
        char host[256] = {};  // Same host buffer as list_streams.
        REQUIRE(gethostname(host, sizeof host - 1) == 0);
        std::filesystem::create_directories(file.parent_path());
        owner.open([&] { return open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600); });
        REQUIRE(owner.get() >= 0);
        using caliper_net::Json;
        Json row = Json::object();
        REQUIRE(caliper_test::own_stream_file(owner.get(), row));
        // The list checks that the port matches the link. No socket opens.
        const int port = 50001;
        link = "ws://127.0.0.1:" + std::to_string(port) + CALIPER_NET_PATH "?token=" + name;
        row.set("port", Json(port));
        row.set("stream_url", Json(link));
        row.set("host", Json(std::string(host)));
        row.set("pid", Json(getpid()));
        row.set("session", Json(name));
        row.set("start_unix_ms", Json((int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count()));
        const auto text = row.dump();
        REQUIRE(write(owner.get(), text.data(), text.size()) == (ssize_t)text.size());
    }
};

struct SessionRows {
    TempDir data{"session-rows"};
    caliper_live::SessionList list{data.path.string()};
    HeadlessLandingUi ui;
    LandingScreen landing;
    LandingScreen::Context ctx;
    std::vector<std::string> attached;
    int cancelled = 0;

    SessionRows() {
        landing.show_section(LandingScreen::Section::sessions);
        ctx.sessions = &list;
        ctx.attach = [](const std::string&) { FAIL("Expected a stream"); };
        ctx.attach_url = [&](const auto& request) {
            // begin_stream cancels the old request and delivers its answer before it publishes the new one.
            if (!attached.empty()) landing.set_attaching({});
            attached.push_back(request.link);
            landing.set_attaching(request, [&] { ++cancelled; });
        };
    }

    void draw() { landing.draw(ctx); }

    std::array<float, 4> rect(const std::string& name) const {
        std::array<float, 4> r{};
        REQUIRE_MESSAGE(landing.item_rect(name, r.data()), name);
        return r;
    }
};

}  // namespace

TEST_CASE_FIXTURE(SessionRows, "A removed row leaves Attach disabled until a person selects another row") {
    ListedStream first(data, "one");
    const auto frame = [&] { ui.frame([&] { draw(); }); };
    frame();
    REQUIRE(list.find("one") >= 0);
    auto& io = ImGui::GetIO();
    SUBCASE("Enter") {
        io.AddKeyEvent(ImGuiKey_Enter, true);
    }
    SUBCASE("Release of Attach") {
        const auto button = rect("session:attach");
        io.AddMousePosEvent(button[0] + button[2] / 2, button[1] + button[3] / 2);
        frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        frame();
        REQUIRE(ImGui::IsAnyItemActive());
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    }

    ListedStream next(data, "two");
    REQUIRE(std::filesystem::remove(first.file));
    REQUIRE(list.refresh(true));
    REQUIRE(list.find("one") < 0);
    REQUIRE(list.find("two") >= 0);
    frame();
    CHECK(attached.empty());

    io.AddKeyEvent(ImGuiKey_Enter, false);
    caliper_ui::ControlPress press;
    press.offer("session:attach");
    frame();
    CHECK_FALSE(press.finish());
    io.AddKeyEvent(ImGuiKey_Enter, true);
    frame();
    CHECK(attached.empty());

    io.AddKeyEvent(ImGuiKey_Enter, false);
    io.AddKeyEvent(ImGuiKey_DownArrow, true);
    frame();
    io.AddKeyEvent(ImGuiKey_DownArrow, false);
    io.AddKeyEvent(ImGuiKey_Enter, true);
    frame();
    CHECK((attached == std::vector{next.link}));
}

TEST_CASE_FIXTURE(SessionRows, "Enter needs a first row that the last draw showed") {
    const auto frame = [&] { ui.frame([&] { draw(); }); };
    frame();
    REQUIRE(list.sessions().empty());
    ListedStream first(data, "one");
    REQUIRE(list.refresh(true));
    REQUIRE(list.find("one") >= 0);
    auto& io = ImGui::GetIO();
    io.AddKeyEvent(ImGuiKey_Enter, true);
    frame();
    CHECK(attached.empty());
    io.AddKeyEvent(ImGuiKey_Enter, false);
    frame();
    io.AddKeyEvent(ImGuiKey_Enter, true);
    frame();
    CHECK((attached == std::vector{first.link}));
}

TEST_CASE_FIXTURE(SessionRows, "A double-click replaces a pending attach and leaves Cancel at the new row") {
    ListedStream first(data, "one"), next(data, "two");
    const auto paint = [&] { draw(); };
    landing.show_section(LandingScreen::Section::projects);
    ui.press("section:sessions", paint);
    REQUIRE(list.sessions().size() == 2);
    // Only a row double-click can replace the pending row while Attach and Enter mean Cancel.
    ui.double_click_center(rect("session-row:one").data(), paint);
    REQUIRE((attached == std::vector{first.link}));
    ui.double_click_center(rect("session-row:two").data(), paint);
    REQUIRE((attached == std::vector{first.link, next.link}));
    CHECK(cancelled == 0);
    // Only a row request replaces Attach with Cancel. A link request leaves Attach in the draw.
    float button[4];
    CHECK_FALSE(landing.item_rect("session:attach", button));
    ui.press("session:cancel", paint);
    CHECK(cancelled == 1);
    ui.frame(paint);   // The footer chooses its action before it handles Cancel.
    CHECK(landing.item_rect("session:attach", button));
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
    ctx.attach_url = [&](const auto& request) {
        CHECK((request.link == link));
        calls.push_back("link");
    };
    const auto draw = [&] { landing.draw(ctx); };
    ui.press("session:link", draw);
    ui.type(link.c_str(), draw);

    // The only local row is already selected. Leave the field without a submit.
    ui.press("section:sessions", draw);
    float row[4];
    REQUIRE(landing.item_rect("session-row:local", row));
    REQUIRE_FALSE(ImGui::IsAnyItemActive());
    REQUIRE(calls.empty());

    // Both requests must reach the same draw, before either callback runs.
    caliper_ui::ControlPress press;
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
