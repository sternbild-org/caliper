// The values that a window asked for, until a frame includes the command of each value or the command is refused.
#include "runtime/blueprint_runtime/asked_values.h"

#include <doctest/doctest.h>

#include <optional>

TEST_CASE("own commands: only the newest command of a key ends its asked value") {
    caliper_host::AskedValues asked;
    const auto key = caliper_host::AskedValues::state("level");
    asked.record(key, 1, 1);
    asked.record(key, 2, 2);
    // The page replaced the first command before it was sent, thus it has no answer.
    CHECK_FALSE(asked.answer(1, std::nullopt));
    REQUIRE(asked.asked(key));
    CHECK(*asked.asked(key) == 2);
    // The answer can come before the frame.
    CHECK_FALSE(asked.answer(2, 7));
    asked.show(6);
    CHECK(asked.asked(key));
    asked.show(7);
    CHECK_FALSE(asked.asked(key));
    // Or after it.
    asked.record(key, 3, 3);
    CHECK_FALSE(asked.answer(3, 7));
    CHECK_FALSE(asked.asked(key));
    asked.record(key, 4, 4);
    const auto refused = asked.answer(4, std::nullopt);
    REQUIRE(refused);
    CHECK(refused->first == key);
    CHECK(refused->second == 4);
    CHECK_FALSE(asked.asked(key));
}
