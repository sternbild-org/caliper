// The offscreen host owns the loader and polls the child on the test thread.
// The instrument row must retain the child's fault after the process exits.
#include "embed_fixture.h"
#include "runtime/embed/embed_core.h"

#include <memory>
#include <thread>

TEST_CASE("the instrument row reports the child renderer's start error") {
    using namespace caliper_host;
    if (caliper_test::force_no_gpu()) CALIPER_SKIP_NO_GPU("no device by request");

    const auto desc = base_desc();
    std::unique_ptr<CaliperCore, decltype(&caliper_core_shutdown)> core(
        caliper_core_create(&desc), caliper_core_shutdown);
    REQUIRE(core);
    // The parent needs a valid canvas to share a surface, but draws no frame.
    const auto canvas = offscreen_desc(1, 1);
    if (!caliper_core_attach_canvas(core.get(), nullptr, &canvas)) {
        if (core->renderer->start_error() == "no Metal device")
            CALIPER_SKIP_NO_GPU(core->renderer->start_error());
        FAIL(caliper_core_last_error(core.get()));
    }

    auto& loader = *core->loader;
    caliper_surface::configure(loader, *core->renderer, {}, {});
    REQUIRE(caliper_core_load_instrument(core.get(), "ai.caliperapp.hello-world"));
    const auto& row = loader.at(core->active_instrument);
    REQUIRE(row.process);
    while (row.process) {
        loader.poll_processes();
        std::this_thread::yield();
    }
    CHECK(row.status == InstrumentStatus::Quarantined);
    CHECK(row.status_text == "CALIPER_TEST_RENDERER_FAIL=1 made its start fail");
}
