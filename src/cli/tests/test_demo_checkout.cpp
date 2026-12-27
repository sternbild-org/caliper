// A missing demo repository has no verified revision.
#include "cli/demo_checkout.h"
#include "cli/tests/demo_support.h"

TEST_CASE("an absent demo repository has no revision") {
    TempDir temp("demo-revision");
    const DemoCheckout checkout("git", temp.str("missing"));
    CHECK(checkout.head().empty());
    CHECK(checkout.revision().empty());
}
