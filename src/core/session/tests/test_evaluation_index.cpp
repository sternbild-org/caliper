// A result belongs to exactly one run, measured step, input and seed.
#include "core/session/evaluation_index.h"

#include "support/alive/evaluation_packet.h"

#include <doctest/doctest.h>

namespace {
using namespace caliper_builder;
using alive_test::evaluation_packet;

EvaluationInput sample() {
    return {TensorData::from_bytes(DType::u8, {1, 2}, {3, 4}).tensor,
            {{"occlude", {{"size", 1}, {"stride", 1}, {"fill", 0}}}}, {"scores"}};
}

TEST_CASE("equal evaluation keys share a result across requests and input allocations") {
    EvaluationIndex index;
    const auto first = evaluation_packet('a', 0, false, {"reply"});
    const auto next = evaluation_packet('b', 0, false, {"reply"});
    index.insert("run", sample(), std::nullopt, first);
    const auto held = index.find("run", 0, sample(), std::nullopt);
    REQUIRE(held.valid());
    index.insert("run", sample(), std::nullopt, next);
    CHECK(index.find("run", 0, sample(), std::nullopt).storage_owner() == next.storage_owner());
    CHECK(held.storage_owner() == first.storage_owner());
}

TEST_CASE("a different model state or input cannot reuse an evaluation") {
    EvaluationIndex index;
    const auto answer = evaluation_packet('a', 7, false, {"reply"});
    index.insert("run", sample(), 0, answer);
    auto input = sample();
    REQUIRE(index.find("run", 7, input, 0).valid());
    CHECK_FALSE(index.find("other", 7, input, 0).valid());
    CHECK_FALSE(index.find("run", 6, input, 0).valid());
    SUBCASE("bytes") { input.tensor = TensorData::from_bytes(DType::u8, {1, 2}, {3, 5}).tensor; }
    SUBCASE("shape") { input.tensor = TensorData::from_bytes(DType::u8, {2}, {3, 4}).tensor; }
    SUBCASE("type") { input.tensor = TensorData::from_bytes(DType::i8, {1, 2}, {3, 4}).tensor; }
    SUBCASE("expansion") { input.expansion["occlude"]["fill"] = 1; }
    SUBCASE("outputs") { input.outputs.push_back("probs"); }
    REQUIRE(input.tensor.valid());
    CHECK_FALSE(index.find("run", 7, input, 0).valid());
}

TEST_CASE("a deterministic evaluation, seed zero and other seeds have separate results") {
    EvaluationIndex index;
    const auto deterministic = evaluation_packet('a', 1, false, {"reply"});
    const auto zero = evaluation_packet('b', 1, false, {"reply"});
    const auto random = evaluation_packet('c', 1, false, {"reply"});
    index.insert("run", sample(), std::nullopt, deterministic);
    index.insert("run", sample(), 0, zero);
    index.insert("run", sample(), 1, random);
    CHECK(index.find("run", 1, sample(), std::nullopt).storage_owner() == deterministic.storage_owner());
    CHECK(index.find("run", 1, sample(), 0).storage_owner() == zero.storage_owner());
    CHECK(index.find("run", 1, sample(), 1).storage_owner() == random.storage_owner());
    CHECK_FALSE(index.find("run", 1, sample(), 2).valid());
}

TEST_CASE("an unstamped evaluation never enters the index or replaces step zero") {
    EvaluationIndex index;
    const auto measured = evaluation_packet('a', 0, false, {"reply"});
    index.insert("run", sample(), 0, measured);
    index.insert("run", sample(), 0, evaluation_packet('b', -1, false, {"reply"}));
    index.insert("run", sample(), 0, sample().tensor);
    CHECK_FALSE(index.find("run", -1, sample(), 0).valid());
    CHECK(index.find("run", 0, sample(), 0).storage_owner() == measured.storage_owner());
}

}  // namespace
