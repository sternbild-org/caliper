// The session queue dispatches pane commands and publishes the document for the next read.
#include "app/builder/session_builder_port.h"

#include "app/builder/node_editor_live.h"
#include "core/session/frame_snapshot.h"

#include <utility>

namespace caliper_host {

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using cb::CommandInvocation;
using cb::CommandResult;

SessionBuilderPort::SessionBuilderPort(cb::Session& session, std::function<bool()> busy,
                                       std::function<uint64_t()> version)
    : session_(session), busy_(std::move(busy)), version_(std::move(version)) {}

bool SessionBuilderPort::ready() const {
    // Construction can precede the first publication. The pane needs the
    // document and its piece files together before it requests a list.
    return (!busy_ || !busy_()) && (session_.queue().can_follow_job() || session_.frame_snapshot());
}

std::future<CommandResult> SessionBuilderPort::submit(CommandInvocation inv) {
    auto& queue = session_.queue();
    auto result = queue.submit_following(std::move(inv));
    // The headless owner has no next frame to dispatch the input.
    if (queue.can_follow_job()) queue.drain();
    return result;
}

std::future<CommandResult> SessionBuilderPort::submit_edits(std::vector<CommandInvocation> edits) {
    auto& queue = session_.queue();
    auto result = queue.submit_edits(std::move(edits));
    if (queue.can_follow_job()) queue.drain();
    return result;
}

std::optional<cb::OpenBlueprint> SessionBuilderPort::open_blueprint() const {
    const auto frame = session_.window_frame();
    if (!frame || !frame->editor.document) return std::nullopt;
    return *frame->editor.document;
}

blueprint::SourceResolver SessionBuilderPort::resolver() const {
    return cb::FrameCatalog::resolver(catalog());
}

std::shared_ptr<const cb::FrameCatalog> SessionBuilderPort::catalog() const {
    const auto frame = session_.window_frame();
    return frame ? frame->catalog : nullptr;
}

uint64_t SessionBuilderPort::version() const {
    if (version_) return version_();
    const auto frame = session_.window_frame();
    return frame ? frame->edit_version : 0;
}

bool SessionBuilderPort::history_job_open() const {
    const auto frame = session_.window_frame();
    return frame && frame->history_job_open;
}

bool SessionBuilderPort::can_undo() const {
    const auto frame = session_.window_frame();
    return frame && !frame->history_job_open && frame->history->can_undo();
}

bool SessionBuilderPort::can_redo() const {
    const auto frame = session_.window_frame();
    return frame && !frame->history_job_open && frame->history->can_redo();
}

std::vector<std::string> SessionBuilderPort::dim_names(const std::string& catalog_id) const {
    return names_ ? names_(catalog_id) : std::vector<std::string>();
}

NodeEditorLiveSnapshot SessionBuilderPort::live_snapshot() const {
    const auto frame = session_.window_frame();
    return frame ? capture_node_editor_live_snapshot(*frame) : NodeEditorLiveSnapshot{};
}

}  // namespace caliper_host
