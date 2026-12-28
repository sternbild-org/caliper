// This test owns one fixture host and drives the library on the test thread.
// Check the exported descriptor and the log that the host receives.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
// --8<-- [start:example]
#include <doctest/doctest.h>
#include <caliper/fixture_host.h>
#include <string>

extern "C" const CaliperInstrumentDescriptor* caliper_instrument_descriptor();

TEST_CASE("the example instrument logs its greeting at initialization") {
    caliper::testing::FixtureHost fx;
    const CaliperInstrumentDescriptor* d = caliper_instrument_descriptor();
    REQUIRE(d != nullptr);
    CHECK(d->abi_epoch == CALIPER_ABI_EPOCH);
    CHECK(std::string(d->id) == "ai.caliperapp.my-instrument");

    void* self = d->api.create();
    REQUIRE(self != nullptr);
    if (d->api.initialize(self, fx.host())) {
        CHECK(fx.log_contains("hi"));
        CaliperFrameInfo fi{};
        fi.struct_size = sizeof fi;
        fi.fb_width = 640;
        fi.fb_height = 480;
        fi.dpi_scale = 2.0f;
        d->api.frame(self, &fi);
        d->api.cleanup(self);
    } else {
        FAIL_CHECK("The instrument refused the fixture host.");
    }
    d->api.destroy(self);
}
// --8<-- [end:example]
