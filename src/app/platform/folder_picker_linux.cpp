// The frame thread owns one directory dialog. Only the child waits for the
// user. Copies of the chooser in the start screen share the pending answer.
#include "app/platform/folder_picker.h"
#include "core/platform/child_process.h"

#include <memory>
#include <utility>
#include <unistd.h>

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
        if (child) return done({});
        caliper_runner::ChildSpec spec;
        spec.program = kZenity;
        spec.args = {"--file-selection", "--directory"};
        if (!request.prompt.empty()) spec.args.push_back("--ok-label=" + request.prompt);
        if (!request.start.empty()) {
            // A trailing slash selects the initial directory, not a file name.
            spec.args.push_back("--filename=" + request.start + (request.start.back() == '/' ? "" : "/"));
        }
        spec.env = caliper_runner::current_environment();
        spec.pipe_output = true;
        spec.inherit_stderr = true;  // Diagnostics must never become part of the path.
        child = caliper_runner::start_child(spec, nullptr);
        if (!child) return done({});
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
        // Zenity writes one absolute path and a line ending. The path itself
        // can contain spaces and newlines. Cancel and errors have no result.
        if (code || folder.empty() || folder.front() != '/' || folder.find('\0') != std::string::npos)
            folder.clear();
        else if (folder.back() == '\n')
            folder.pop_back();
        std::exchange(answer, {})(folder);
    }
};
}  // namespace

FolderChooser native_folder_chooser(GLFWwindow*, bool hidden) {
    if (hidden) return FolderChooser::hidden();
    static const bool available = ::access(kZenity, X_OK) == 0;
    if (!available) return {};
    auto dialog = std::make_shared<DirectoryDialog>();
    return {[dialog](const FolderRequest& request, FolderChooser::Answer done) {
                dialog->open(request, std::move(done));
            },
            [dialog] { dialog->poll(); }};
}
}  // namespace caliper_host
