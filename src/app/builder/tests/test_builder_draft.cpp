// An invalid draft retains its text and diagnostics until the user leaves the editor.
#include "app/builder/builder_draft.h"

#include <doctest/doctest.h>

TEST_CASE("A draft keeps validation errors until reset" * doctest::test_suite("components")) {
    caliper_host::BuilderDraft draft;
    draft.start(true, "broken = [");
    const auto check = draft.validate({});
    REQUIRE(check.error);
    CHECK(draft.pending());
    CHECK(draft.text() == "broken = [");
    CHECK_FALSE(draft.diagnostics().empty());
    draft.start(false, "original");
    CHECK_FALSE(draft.pending());
    CHECK(draft.diagnostics().empty());
    CHECK(draft.text() == "original");
}
