// The frame thread owns one directory dialog. Only the child waits for the
// user. Copies of the chooser in the start screen share the pending answer.
#include "app/platform/folder_picker.h"
#include "core/platform/child_process.h"

#include <memory>
#include <utility>

namespace caliper_host {
namespace {
// Ubuntu installs the desktop dialog here. A host without it keeps the
// in-app chooser. The child gets a program path and arguments, never a shell.
constexpr char kZenity[] = "/usr/bin/zenity";

struct DirectoryDialog {
    std::unique_ptr<caliper_runner::ChildProcess> child;
    FolderChooser::Answer answer;
    std::string output;

    ~DirectoryDialog() {
        if (!child) return;
        child->terminate();
        std::int64_t code;
        child->wait(&code);
    }

    void open(const FolderRequest& request, FolderChooser::Answer done) {
        if (child) return done(std::nullopt);
        caliper_runner::ChildSpec spec;
        spec.program = kZenity;
        spec.args = {"--file-selection", "--directory"};
        // Zenity 4 accepts a title but rejects a button label for file selection.
        if (!request.prompt.empty()) spec.args.push_back("--title=" + request.prompt);
        if (!request.start.empty()) {
            // A trailing slash selects the initial directory, not a file name.
            spec.args.push_back("--filename=" + request.start + (request.start.back() == '/' ? "" : "/"));
        }
        spec.env = caliper_runner::current_environment();
        spec.pipe_output = true;
        spec.inherit_stderr = true;  // Diagnostics must never become part of the path.
        child = caliper_runner::start_child(spec, nullptr);
        if (!child) return done(std::nullopt);
        answer = std::move(done);
    }

    void poll() {
        if (!child) return;
        std::int64_t code;
        const bool ended = child->poll(&code);
        output += child->read_output();
        if (!ended) return;
        child.reset();
        auto folder = std::exchange(output, {});
        auto done = std::exchange(answer, {});
        // Zenity Help, Usage, Exit Codes. Only status 1 means Cancel.
        if (code == 1) return done(std::string{});
        if (code != 0 || folder.empty() || folder.front() != '/' || folder.find('\0') != std::string::npos)
            return done(std::nullopt);
        // Strip only the line ending. A path can itself end in a newline.
        if (folder.back() == '\n') folder.pop_back();
        done(std::move(folder));
    }
};
}  // namespace

FolderChooser native_folder_chooser(GLFWwindow*, bool hidden) {
    if (hidden) return FolderChooser::hidden();
    auto dialog = std::make_shared<DirectoryDialog>();
    return {[dialog](const FolderRequest& request, FolderChooser::Answer done) {
                dialog->open(request, std::move(done));
            },
            [dialog] { dialog->poll(); }};
}
}  // namespace caliper_host
