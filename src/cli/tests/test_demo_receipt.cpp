// The app and installer use different rules for an invalid entry in the terms array.
#include "cli/demo_receipt.h"

#include <doctest/doctest.h>

TEST_CASE("receipt decode keeps the installation and launch rules for mixed entries") {
    using caliper_host::DemoReceipt;
    const std::string raw = R"({"accepted_licenses":["first",null,"last"],"models_downloaded":true})";
    const auto install = DemoReceipt::decode(raw, DemoReceipt::Use::Install);
    const auto launch = DemoReceipt::decode(raw, DemoReceipt::Use::Launch);
    CHECK(install.accepted_licenses == std::vector<std::string>{"first"});
    CHECK(launch.accepted_licenses == std::vector<std::string>({"first", "last"}));
    CHECK(launch.models_downloaded);
    CHECK_FALSE(launch.installed_commit.has_value());
}
