// Check independent navigation requests before and after frame dispatch.
#include "app/pages/landing_navigation.h"

#include <doctest/doctest.h>

TEST_CASE("a landing action stays pending until the screen handles that action") {
    LandingNavigation navigation;
    navigation.show(LandingNavigation::Section::demos);
    navigation.request_sessions();
    navigation.request_live();
    navigation.request_run();
    CHECK(navigation.section() == LandingNavigation::Section::demos);
    CHECK(navigation.open_sessions());
    CHECK(navigation.section() == LandingNavigation::Section::sessions);
    CHECK_FALSE(navigation.open_sessions());
    CHECK(navigation.take_live_request());
    CHECK_FALSE(navigation.take_live_request());
    CHECK(navigation.take_run_request());
    CHECK_FALSE(navigation.take_run_request());
}

TEST_CASE("the landing list keeps a scroll request after it consumes the command and step") {
    LandingNavigation navigation;
    navigation.enter_command();
    navigation.request_scroll();
    navigation.add_step(1);
    navigation.add_step(-1);
    navigation.add_step(-1);
    CHECK(navigation.step() == -1);
    CHECK(navigation.enter_requested());
    navigation.clear_step();
    navigation.clear_enter();
    CHECK(navigation.step() == 0);
    CHECK_FALSE(navigation.enter_requested());
    CHECK(navigation.scroll_requested());
    navigation.clear_scroll();
    CHECK_FALSE(navigation.scroll_requested());
}
