// The desktop uses the selected session for both the demo and its program requests.
#include "embed_fixture.h"
#include "../support/net_hub.h"
#include "app/platform/desktop.h"
#include "caliper/live.h"

#include <memory>

TEST_CASE("live demo: the selected producer must support programs and interpretation") {
    hub_test::HubOptions options;
    options.allow_control = true;
    hub_test::HubRunner hub(options);
    auto caps = hub_test::kProducer31;
    bool eligible = false;
    SUBCASE("both capabilities") {
        caps.push_back(CALIPER_NET_CAP_PROGRAMS);
        caps.push_back(CALIPER_NET_CAP_INTERPRETATION);
        eligible = true;
    }
    SUBCASE("no programs") { caps.push_back(CALIPER_NET_CAP_INTERPRETATION); }
    SUBCASE("no interpretation") { caps.push_back(CALIPER_NET_CAP_PROGRAMS); }
    hub_test::FakeProducer selected("selected", 1), other("other", 2);
    selected.caps = caps;
    for (auto* peer : {&selected, &other}) {
        REQUIRE(peer->connect(hub.url()));
        while (!peer->welcomed && !peer->closed) peer->poll(-1);
        REQUIRE(peer->welcomed);
        // The reply follows the views that the producer sends on welcome.
        peer->send(hub_test::wire::Ping{1});
        while (!peer->last<hub_test::wire::Pong>() && !peer->closed) peer->poll(-1);
        REQUIRE_FALSE(peer->closed);
    }

    auto desc = base_desc();
    std::unique_ptr<CaliperCore, decltype(&caliper_core_shutdown)> core(caliper_core_create(&desc), caliper_core_shutdown);
    REQUIRE(core);
    auto canvas = offscreen_desc(1, 1);
    if (caliper_test::force_no_gpu() || !caliper_core_attach_canvas(core.get(), nullptr, &canvas))
        CALIPER_SKIP_NO_GPU(caliper_core_last_error(core.get()));
    CHECK_FALSE(caliper_host::supports_live_interpretation(core.get()));
    const auto link = caliper_host::session_link(hub.url(), selected.chosen);
    REQUIRE_FALSE(link.empty());
    REQUIRE(caliper_core_live_attach_url(core.get(), link.c_str()));
    CaliperLiveStatus status{};
    status.struct_size = sizeof status;
    REQUIRE(caliper_core_live_status(core.get(), &status, 0));
    while (status.pending) {
        selected.poll(20);
        REQUIRE_FALSE(selected.closed);
        REQUIRE(caliper_core_live_poll(core.get()) >= 0);
        REQUIRE(caliper_core_live_status(core.get(), &status, 0));
    }
    REQUIRE(status.session);
    CHECK(status.session == selected.chosen);
    CHECK(caliper_host::supports_live_interpretation(core.get()) == eligible);
}
