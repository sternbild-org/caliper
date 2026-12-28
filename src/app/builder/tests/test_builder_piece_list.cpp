// A workspace change during a scan must discard the old result.
#include "app/builder/builder_piece_list.h"

#include <doctest/doctest.h>

namespace {

namespace cb = caliper_builder;

struct ScanPort : caliper_host::BuilderPort {
    std::promise<cb::CommandResult> reply;
    std::future<cb::CommandResult> submit(cb::CommandInvocation command) override {
        CHECK(command.name == "piece.list");
        reply = {};
        return reply.get_future();
    }
    std::future<cb::CommandResult> submit_edits(std::vector<cb::CommandInvocation>) override { return {}; }
    std::optional<cb::OpenBlueprint> open_blueprint() const override { return {}; }
    cb::blueprint::SourceResolver resolver() const override { return {}; }
};

TEST_CASE("A workspace change retires a pending piece list" * doctest::test_suite("components")) {
    ScanPort port;
    caliper_host::BuilderPieceList list;
    CHECK_FALSE(list.update(port, 1));
    CHECK_FALSE(list.update(port, 2));
    port.reply.set_value(cb::CommandResult::success("old", {"old"}));
    CHECK_FALSE(list.update(port, 2));
    REQUIRE(list.pending());
    CHECK(list.revision() == 0);
    CHECK(list.pieces().is_null());

    const auto current = cb::CommandResult::success("new", {"new"});
    port.reply.set_value(current);
    CHECK_FALSE(list.update(port, 2));
    CHECK_FALSE(list.pending());
    CHECK(list.revision() == 1);
    CHECK(list.pieces() == current.result());
    list.invalidate();
    CHECK_FALSE(list.update(port, 2));
    port.reply.set_value(current);
    CHECK_FALSE(list.update(port, 2));
    CHECK(list.revision() == 1);
}

}  // namespace
