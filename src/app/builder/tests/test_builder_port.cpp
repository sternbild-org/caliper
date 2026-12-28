// Each port has its own revision sequence.
#include "app/builder/builder_port.h"

#include <doctest/doctest.h>

namespace {

namespace cb = caliper_builder;

struct EmptyPort : caliper_host::BuilderPort {
    std::future<cb::CommandResult> submit(cb::CommandInvocation) override { return {}; }
    std::future<cb::CommandResult> submit_edits(std::vector<cb::CommandInvocation>) override { return {}; }
    std::optional<cb::OpenBlueprint> open_blueprint() const override { return {}; }
    cb::blueprint::SourceResolver resolver() const override { return {}; }
};

TEST_CASE("A port without a session revision requests a new document on each read" * doctest::test_suite("components")) {
    EmptyPort first, second;
    const auto initial = first.version();
    CHECK(first.version() != initial);
    CHECK(second.version() == initial);
}

}  // namespace
