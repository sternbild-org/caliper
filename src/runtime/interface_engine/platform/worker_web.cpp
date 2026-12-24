#include "runtime/interface_engine/ui_live.h"

namespace caliper_ui {
std::unique_ptr<UiLivePanel> make_live_worker(UiPieceInput&) {
    // The browser owns the event loop. Yield at the document frame deadline.
    return {};
}
}
