// The doctest main of the blueprint runtime's tests. It releases the canvas and then counts the GPU skips.
#define DOCTEST_CONFIG_IMPLEMENT
#include "../../../../tests/support/gpu_skip.h"

// Keep the Windows near macro out of the canvas helpers.
#undef near
#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"

#include "../../../../tests/support/interface_engine/test_clock.h"
namespace { ScopedUiClock test_clock; }

REGISTER_LISTENER("caliper_case_counter", 0, caliper_test::CaseCounter);

int main(int argc, char** argv) {
    const int result = doctest::Context(argc, argv).run();
    blueprint_test::reset_canvas();
    return caliper_test::finish(result);
}
