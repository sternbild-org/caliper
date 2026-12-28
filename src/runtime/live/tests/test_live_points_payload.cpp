// Frame-thread retirement must keep a shared import until the last payload
// releases it. Undrawn payloads need no backend or completion wait.
#include "runtime/live/live_points_payload.h"

#include <doctest/doctest.h>

TEST_CASE("live points retire an undrawn sample without releasing the current import") {
    using namespace caliper_live_views;
    PointBuffers buffers;
    Import shared;
    shared.refs = 2;
    PointsPayload older;
    older.pos = &shared;
    PointsPayload current = older;

    buffers.retire(older);
    CHECK_FALSE(buffers.read_done());
    CHECK(shared.refs == 2);
    buffers.poll();
    CHECK(buffers.read_done());
    CHECK(shared.refs == 1);
    CHECK(current.pos == &shared);
    buffers.drop_payload(current);
    CHECK(shared.refs == 0);
    CHECK(current.pos == nullptr);
}
