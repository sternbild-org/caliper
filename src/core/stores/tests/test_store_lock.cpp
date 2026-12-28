// StoreLock: the threads get the lock of a DuckDB store in the order in which they came.
#include <doctest/doctest.h>

#include "core/stores/remote_query.h"
#include "core/stores/store_lock.h"

#include <memory>
#include <thread>
#include <utility>
#include <vector>

using caliper_host::RemoteQueryCancellation;
using caliper_host::StoreLock;

TEST_CASE("store lock: a thread that locks again at once comes after the threads that wait") {
    StoreLock lock;
    std::vector<int> served;   // only the holder of the lock writes it
    auto held = std::make_unique<StoreLock::Turn>(lock);
    REQUIRE(held->wait());
    auto second = std::make_unique<StoreLock::Turn>(lock);
    auto third = std::make_unique<StoreLock::Turn>(lock);
    const auto serve = [&](std::unique_ptr<StoreLock::Turn> turn, int number) {
        if (turn->wait()) served.push_back(number);
    };
    // The place gives the order. The start of a wait does not.
    std::thread later(serve, std::move(third), 3);
    std::thread sooner(serve, std::move(second), 2);

    auto again = std::make_unique<StoreLock::Turn>(lock);
    held.reset();
    again->wait();
    const std::vector<int> before = served;
    again.reset();
    sooner.join();
    later.join();
    CHECK(before == std::vector<int>{2, 3});
}

TEST_CASE("store lock: a cancelled waiter leaves the order and the next one gets the lock") {
    StoreLock lock;
    RemoteQueryCancellation cancellation;
    auto held = std::make_unique<StoreLock::Turn>(lock);
    REQUIRE(held->wait());
    auto waiting = std::make_unique<StoreLock::Turn>(lock);
    StoreLock::Turn next(lock);

    bool got = true;
    std::thread lane([&] {
        got = cancellation.wait_for(*waiting);
        waiting.reset();
    });
    cancellation.cancel();
    lane.join();   // the holder still has the lock
    CHECK_FALSE(got);

    held.reset();
    CHECK(next.wait());
}

TEST_CASE("store lock: a cancelled lane does not take a free lock") {
    StoreLock lock;
    RemoteQueryCancellation cancellation;
    cancellation.cancel();
    {
        StoreLock::Turn turn(lock);
        CHECK_FALSE(cancellation.wait_for(turn));
    }
    StoreLock::Turn after(lock);
    CHECK(after.wait());
}
