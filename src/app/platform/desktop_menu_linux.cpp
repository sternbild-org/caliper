// The Linux frame loop has no native menu. It retains no callbacks and
// dispatches no menu selections.
#include "app/platform/desktop_menu.h"

namespace caliper_host {
struct DesktopMenu::Impl {};
DesktopMenu::DesktopMenu(GLFWwindow*, Enabled) {}
DesktopMenu::~DesktopMenu() = default;
void DesktopMenu::dispatch() {}
}  // namespace caliper_host
