// The page shows a refusal only in build mode and only for an edit that could change the document.
#include "app/builder/builder_page_bar.h"

#include "protocol/caliper_codes.gen.h"

#include <doctest/doctest.h>

TEST_CASE("The builder bar omits an empty edit and reports a busy command" * doctest::test_suite("components")) {
    using caliper_builder::Error;
    using caliper_host::builder_page_bar::status;
    const Error busy(caliper_codes::kCommandBusy, "Pending edit");
    CHECK_FALSE(status(false, busy));
    CHECK_FALSE(status(true, {}));
    CHECK_FALSE(status(true, Error(caliper_codes::kBuilderNothing, "No change")));
    const auto item = status(true, busy);
    REQUIRE(item);
    CHECK(item->fact == caliper_ui::StatusFact::refusal);
    CHECK(item->text == busy.code);
    CHECK(item->note == busy.message);
    CHECK(item->name == "status:builder-error");
}
