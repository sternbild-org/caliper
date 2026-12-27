// These desktops have no macOS Dock. Record the inapplicable case on
// the test thread without a device query or a GPU failure.
#include "support/gfx/backend.h"
#include "support/gpu_skip.h"

void caliper_test::check_dock() {
    CALIPER_SKIP_NOT_APPLICABLE("only macOS has a Dock icon to suppress");
}
