// Tests of how a pending stream attachment affects page navigation.
#include "app/shell/stream_attach.h"

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <utility>

TEST_CASE("app session: deferred managed streams preserve blueprint navigation") {
    using caliper_host::StreamAttachIntent;
    using caliper_host::StreamAttachRequest;

    std::optional<StreamAttachRequest> pending = StreamAttachRequest{"managed stream", StreamAttachIntent::Managed};
    auto request = std::move(*pending);
    pending.reset();
    CHECK(request.link == "managed stream");
    CHECK_FALSE(request.keeps_page(false, false));
    CHECK(request.keeps_page(false, true));
    CHECK(request.keeps_page(true, false));

    pending = StreamAttachRequest{"explicit stream"};
    request = std::move(*pending);
    CHECK(request.link == "explicit stream");
    CHECK_FALSE(request.keeps_page(true, false));
    CHECK_FALSE(request.keeps_page(false, true));

    // The demo workspace can finish its switch before the save prompt opens the tab.
    const StreamAttachRequest demo{"external stream", StreamAttachIntent::Demo};
    CHECK(demo.keeps_page(false, false));
    CHECK(demo.keeps_page(false, true));
    CHECK(demo.keeps_page(true, false));
}
