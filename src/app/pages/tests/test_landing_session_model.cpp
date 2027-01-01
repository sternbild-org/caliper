// Check the owner of session selection and the destination of each row action.
#include "app/pages/landing_session_model.h"

#include "app/pages/landing_navigation.h"
#include "compute/live/discovery.h"

#include <doctest/doctest.h>

#include <utility>
#include <vector>

TEST_CASE("A draw confirms a row by token and removal ends automatic selection") {
    LandingSessionModel rows;
    std::vector<caliper_live::SessionEntry> list;
    CHECK_FALSE(rows.select(list, -1, -1));
    CHECK(rows.needs_initial_selection());

    list.resize(2);
    list[0].session = "one";
    list[1].session = "two";
    CHECK_FALSE(rows.select(list, 0, 0));
    std::swap(list[0], list[1]);
    CHECK(rows.select(list, 1, 1));   // Same token at a new index.
    CHECK_FALSE(rows.select(list, 0, 1));   // The click came after the highlight.
    CHECK_FALSE(rows.select(list, 0, 0));
    CHECK(rows.select(list, 0, 0));

    list.clear();
    CHECK_FALSE(rows.select(list, -1, -1));
    CHECK(rows.selected().empty());
    CHECK_FALSE(rows.needs_initial_selection());
}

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
    CHECK_FALSE(sessions.select(rows, selected, selected));
    CHECK_FALSE(sessions.scroll_requested());
    CHECK(sessions.selected() == rows[1].session);

    sessions.request_row(rows[0], false, true, navigation);
    CHECK(sessions.take_session() == rows[0].session);
    CHECK(sessions.take_session().empty());
    sessions.request_row(rows[1], false, false, navigation);
    CHECK(sessions.take_stream().link.empty());
    CHECK(sessions.take_session().empty());

    sessions.request_row(rows[1], false, true, navigation);
    const auto row = sessions.take_stream();
    CHECK(row.link == rows[1].stream_url);
    CHECK(sessions.take_stream().link.empty());
    bool cancelled = false;
    sessions.set_attaching(row, [&] { cancelled = sessions.status().empty(); });
    REQUIRE(sessions.cancel_row());
    CHECK_FALSE(sessions.cancel_link());
    sessions.cancel();
    CHECK(cancelled);
    CHECK_FALSE(sessions.cancel_row());

    sessions.edit("field text", true);
    CHECK(sessions.input_active());
    sessions.request_link();
    const auto field = sessions.take_stream();
    CHECK(field.link == "field text");
    CHECK(sessions.input() == "field text");
    sessions.set_attaching(field, [] {});
    CHECK(sessions.cancel_link());
    CHECK_FALSE(sessions.cancel_row());

    // A deferred request cannot move the active Cancel, even when the links match.
    rows[1].stream_url = field.link;
    sessions.request_row(rows[1], false, true, navigation);
    const auto replacement = sessions.take_stream();
    CHECK(sessions.cancel_link());
    sessions.set_attaching({});
    sessions.set_attaching(replacement, [] {});
    CHECK(sessions.cancel_row());

    CHECK_FALSE(navigation.take_live_request());
    sessions.request_row(rows[0], true, true, navigation);
    CHECK(navigation.take_live_request());
    CHECK(sessions.take_session().empty());
    CHECK(sessions.take_stream().link.empty());
}
