#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

struct GLFWwindow;

namespace caliper_host {

// The visible window owns the menu and dispatches its choices on the frame thread.
class DesktopMenu {
public:
    enum class Action { settings, open_project, new_instrument, attach_session,
                        live_page, undo, redo, command, save, close, find,
                        zoom_in, zoom_out, zoom_reset };
    using Enabled = std::function<bool(Action)>;

    DesktopMenu(GLFWwindow* window, Enabled enabled);
    ~DesktopMenu();

    // An in-window menu takes focus. The page identifies the destination
    // across that interruption and handles items with no keyboard binding.
    using Target = std::vector<std::string>;
    std::function<Target()> target;
    std::function<void(Action)> unbound;
    bool capturing = false;

    // After polling native events and before ImGui::NewFrame().
    void dispatch();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace caliper_host
