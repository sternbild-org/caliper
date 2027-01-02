// The checkpoint remains readable until its replacement succeeds.
#include "core/session/tests/helpers.h"
#include "core/session/util.h"
#include "support/platform/test_proc_posix.h"
#include <stdexcept>

namespace {
using caliper_builder::session_detail::write_file_atomic;
using namespace session_test;

TEST_CASE("checkpoint: a late failure leaves only the previous manifest") {
    const auto dir = fresh_dir("checkpoint-write");
    const auto path = dir + "/state.json";
    const std::string old = R"({"version":1})";
    const std::string next = R"({"version":2})";
    REQUIRE(write_file_atomic(path, old).ok());

    SUBCASE("short flush") {
        caliper_builder::Error error;
        {
            const caliper_test::FileSizeLimit limit(next.size() - 1);
            error = write_file_atomic(path, next);
        }
        CHECK(error.code == caliper_codes::kSessionIo);
        CHECK(error.message == "The file could not be written.");
        CHECK(error.where == path);
    }
    SUBCASE("interruption after sync") {
        CHECK_THROWS_AS(write_file_atomic(path, next, [] { throw std::runtime_error("stop"); }),
                        std::runtime_error);
    }
    CHECK(read_text(path) == old);
    for (const auto& entry : fs::directory_iterator(dir)) CHECK(entry.path() == path);
}

TEST_CASE("checkpoint: the reader sees the previous manifest until rename") {
    const auto path = fresh_dir("checkpoint-reader") + "/state.json";
    REQUIRE(write_file_atomic(path, "previous").ok());
    std::string before;
    REQUIRE(write_file_atomic(path, "replacement", [&] { before = read_text(path); }).ok());
    CHECK(before == "previous");
    CHECK(read_text(path) == "replacement");
}
}  // namespace
