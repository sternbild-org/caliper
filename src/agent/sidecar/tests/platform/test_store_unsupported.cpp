#include <agent/sidecar/key_store.h>

#include <doctest/doctest.h>

using namespace caliper_builder;
using namespace caliper_builder::agent;

TEST_CASE("the unavailable system store refuses access") {
    const auto store = make_system_key_store();
    REQUIRE(store != nullptr);
    CHECK(store->has(kAnthropicProvider).error.code == "keystore.unsupported");
    CHECK(store->set(kAnthropicProvider, "example-key").code == "keystore.unsupported");
}
