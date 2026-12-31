// DesktopMenu translates selections from the AppKit menu bar into ImGui shortcuts.
// CaliperApp::run owns the menu for the visible window. Its callback
// determines which actions the app enables. DesktopMenu tracks the items
// it adds to the existing menu bar and owns the queue of pending selections.
// The frame thread calls dispatch() after it polls native events and before
// ImGui::NewFrame(). The fallback installs no items and dispatches no actions.
#pragma once

#include <functional>
#include <memory>

struct GLFWwindow;

namespace caliper_host {

// Extends the visible macOS application's existing AppKit menu bar.
class DesktopMenu {
public:
    enum class Action { settings, open_project, new_instrument, attach_session,
                        live_page, undo, redo, command, save, close, find,
                        zoom_in, zoom_out, zoom_reset };
    using Enabled = std::function<bool(Action)>;

    DesktopMenu(GLFWwindow* window, Enabled enabled);
    ~DesktopMenu();

    // After polling native events and before ImGui::NewFrame().
    void dispatch();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace caliper_host
