// Check the owner of session selection and the destination of each row action.
#include "app/pages/landing_session_model.h"

#include "app/pages/landing_navigation.h"
#include "compute/live/discovery.h"

#include <doctest/doctest.h>

#include <vector>

TEST_CASE("A session row requests one local attach, stream attach or return to Live") {
    LandingSessionModel sessions;
    LandingNavigation navigation;
    std::vector<caliper_live::SessionEntry> rows(2);
    rows[0].session = "first";
    rows[1].session = "second";
    rows[1].stream_url = "listed stream";

    const int selected = sessions.step(0, 1, (int)rows.size());
    REQUIRE(selected == 1);
    CHECK(sessions.scroll_requested());
    sessions.select(rows, selected);
    CHECK_FALSE(sessions.scroll_requested());
    CHECK(sessions.selected() == rows[1].session);

    sessions.request_row(rows[0], false, true, navigation);
    CHECK(sessions.take_session() == rows[0].session);
    CHECK(sessions.take_session().empty());
    sessions.request_row(rows[1], false, false, navigation);
    CHECK(sessions.take_link().empty());
    CHECK(sessions.take_session().empty());

    sessions.request_row(rows[1], false, true, navigation);
    CHECK(sessions.take_link() == rows[1].stream_url);
    CHECK(sessions.take_link().empty());
    bool cancelled = false;
    sessions.set_attaching(rows[1].stream_url, [&] { cancelled = sessions.status().empty(); });
    REQUIRE(sessions.cancel_row());
    CHECK_FALSE(sessions.cancel_link());
    sessions.cancel();
    CHECK(cancelled);
    CHECK_FALSE(sessions.cancel_row());

    sessions.edit("field text", true);
    CHECK(sessions.input_active());
    sessions.request_link();
    CHECK(sessions.take_link() == "field text");
    CHECK(sessions.input() == "field text");
    sessions.set_attaching(sessions.input(), [] {});
    CHECK(sessions.cancel_link());
    CHECK_FALSE(sessions.cancel_row());

    CHECK_FALSE(navigation.take_live_request());
    sessions.request_row(rows[0], true, true, navigation);
    CHECK(navigation.take_live_request());
    CHECK(sessions.take_session().empty());
    CHECK(sessions.take_link().empty());
}
