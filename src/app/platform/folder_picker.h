#pragma once
// The start screen requests one folder for Open Project or Browse.
// The frame thread receives the answer between draws.

#include <functional>
#include <optional>
#include <string>
#include <utility>

struct GLFWwindow;

namespace caliper_host {

struct FolderRequest {
    std::string prompt;        // the action: "Open" for Open Project, "Choose" for a location
    std::string start;         // the folder it shows first; "" leaves the choice to the platform
    bool can_create = false;   // New Folder in the chooser, for New Project's location
};

class FolderChooser {
public:
    // A path selects a folder. An empty path cancels. A missing result
    // means the native dialog failed and the start screen must take over.
    using Result = std::optional<std::string>;
    using Answer = std::function<void(Result)>;

    FolderChooser() = default;
    template<class Show>
    FolderChooser(Show show, std::function<void()> poll = {})
        : show_(std::move(show)), poll_(std::move(poll)) {}

    explicit operator bool() const { return bool(show_); }
    void operator()(const FolderRequest& request, Answer done) const { show_(request, std::move(done)); }

    // A sheet delivers its own event. A child process needs an exit check
    // before the next frame consumes the answer.
    void poll() const { if (poll_) poll_(); }

    static FolderChooser hidden() {
        // Only the input driver can answer a hidden request with "landing choose".
        return [](const FolderRequest&, Answer) {};
    }

private:
    std::function<void(const FolderRequest&, Answer)> show_;
    std::function<void()> poll_;
};

FolderChooser native_folder_chooser(GLFWwindow* window, bool hidden);
// Show in Finder: a Finder window with the folder selected, as JetBrains' Show
// in Finder and NSWorkspace's file viewer do. The app never calls it when hidden.
void reveal_in_finder(const std::string& folder);

}  // namespace caliper_host
