// Check the guidance for the selected Python environment.
#include "app/pages/demo_feature_guidance.h"

#include <doctest/doctest.h>

using caliper_host::demo_missing_feature_message;

TEST_CASE("demo guidance preserves the feature order in the setup command") {
    CHECK(demo_missing_feature_message("Demo", {}).empty());
    CHECK(demo_missing_feature_message("Demo", {"interp"}) ==
          "Demo requires the interp Python feature (caliper setup interp)");
    CHECK(demo_missing_feature_message("Demo", {"interp", "examples"}) ==
          "Demo requires Python features: interp, examples (caliper setup interp examples)");
}

TEST_CASE("a demo that lacks only Examples names both framework dependencies") {
    const auto text = demo_missing_feature_message("Demo", {"examples"});
    CHECK(text.find("PyTorch, torchvision") != std::string::npos);
    CHECK(text.find("caliper setup examples") != std::string::npos);
}
