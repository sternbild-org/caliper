// Selection callbacks run on the thread that handles the change.
#include <caliper/caliper.hpp>
#include "caliper/live_net.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"
#include "sending_support.h"
#include "test_viewer_helper.h"

#include <doctest/doctest.h>

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

TEST_CASE("selection: on_select runs on the network thread for a viewer and on the caller for select and clear") {
    struct Call {
        std::thread::id thread;
        std::vector<int64_t> ids;
    };
    std::mutex mu;
    std::condition_variable cv;
    std::vector<Call> calls;
    const auto called = [&](size_t count) {
        std::unique_lock<std::mutex> lk(mu);
        cv.wait(lk, [&] { return calls.size() >= count; });
        CHECK(calls.size() == count);
        return calls[count - 1];
    };

    Run sess;
    caliper::ServeOptions serve_opts;
    serve_opts.port = 0;
    serve_opts.control = true;
    sess.serve(serve_opts);
    caliper::ItemSpaceOptions opts;
    opts.on_select = [&](const std::vector<int64_t>& ids) {
        {
            std::lock_guard<std::mutex> lk(mu);
            calls.push_back({std::this_thread::get_id(), ids});
        }
        cv.notify_all();
    };
    auto space = sess.items("batch", opts);
    caliper::SeriesOptions series_opts;
    series_opts.items = "batch";
    sess.series(1.0, "loss", series_opts);
    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(caliper::detail::control_stream_url(sess)));

    wire::Event event;
    event.view = "loss";
    event.type = CALIPER_NET_EVENT_SELECT;
    event.detail = Json::object();
    event.detail.set("space", "batch");
    Json items = Json::array();
    items.push(int64_t(1));
    event.detail.set("items", std::move(items));
    REQUIRE(viewer.send(event));
    // The socket of the viewer moves only during a wait, thus the wait for SELECTION also sends the event.
    wire::Selection selection;
    REQUIRE(viewer.wait_for<wire::Selection>(&selection, [](const wire::Selection& s) { return s.items.size() == 1; }));
    const Call from_viewer = called(1);
    CHECK(from_viewer.thread != std::this_thread::get_id());
    CHECK(from_viewer.ids == std::vector<int64_t>{1});

    space.select({2});
    const Call from_select = called(2);
    CHECK(from_select.thread == std::this_thread::get_id());
    CHECK(from_select.ids == std::vector<int64_t>{2});

    space.clear();
    const Call from_clear = called(3);
    CHECK(from_clear.thread == std::this_thread::get_id());
    CHECK(from_clear.ids.empty());

    viewer.close();
    sess.close();
}
