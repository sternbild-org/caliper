// Check the facts that each page receives before it adds its own status.
#include "app/pages/host_status_items.h"

#include "runtime/ui/window_bars.h"

#include <doctest/doctest.h>

#include <string>

TEST_CASE("the shared status puts the host note after the renderer and device") {
    using caliper_ui::StatusFact;
    set_host_status_note([] { return std::string("host note"); });
    const auto items = host_status_items("metal");
    set_host_status_note({});

    REQUIRE(items.size() == 3);
    CHECK(items[0].fact == StatusFact::renderer);
    CHECK(items[1].fact == StatusFact::device);
    CHECK(items[2].fact == StatusFact::address);
    CHECK(items[2].text == "host note");
    CHECK(host_status_items("metal").size() == 2);
}
