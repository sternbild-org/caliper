// A failed frame leaves the table and tabs for the backend checkpoint.
#include "runtime/interface_engine/ui_layout_scope.h"

#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

#include <string>

TEST_CASE("layout cleanup distinguishes a complete frame from an aborted frame") {
    struct Backend : caliper_ui::test::Backend {
        std::string closed;
        void end_tab_item() override { closed += "item "; }
        void end_tab_bar() override { closed += "bar "; }
        void end_table() override { closed += "table "; }
        void disabled_end() override { closed += "disabled"; }
    } backend;

    caliper_ui::UiLayoutScope layout;
    layout.begin_disabled();
    layout.begin_table();
    layout.begin_tab_bar();
    layout.begin_tab_item();

    SUBCASE("normal return closes each control from the inside out") {
        layout.finish(backend);
        CHECK(backend.closed == "item bar table disabled");
    }
    SUBCASE("abort closes only the disabled block") {
        layout.abort(backend);
        CHECK(backend.closed == "disabled");
    }
    CHECK(layout.controls_match({}));
}
