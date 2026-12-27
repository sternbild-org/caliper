// BuilderPort gives the pane access to the published document and the command queue.
// The caller owns the version counter on its thread. The session handles commands and reports errors in replies.
#pragma once

#include "app/builder/node_editor_live.h"
#include "core/blueprint/validate.h"
#include "core/commands/command.h"
#include "core/session/frame_snapshot.h"
#include "core/session/session.h"

#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace caliper_host {

class BuilderPort {
public:
    virtual ~BuilderPort() = default;
    // False while the session must be left alone (a long command runs on the
    // app's worker): the pane then sends nothing and computes nothing new.
    virtual bool ready() const { return true; }
    // The app drains the session queue and runs imports and piece usage scans on its worker.
    virtual std::future<caliper_builder::CommandResult> submit(caliper_builder::CommandInvocation inv) = 0;
    // The queue keeps all commands of a gesture together.
    virtual std::future<caliper_builder::CommandResult> submit_edits(
        std::vector<caliper_builder::CommandInvocation> edits) = 0;
    // Only a session can hold the history across worker replies.
    virtual bool history_job_open() const { return false; }
    virtual std::optional<caliper_builder::OpenBlueprint> open_blueprint() const = 0;
    virtual caliper_builder::blueprint::SourceResolver resolver() const = 0;
    virtual std::shared_ptr<const caliper_builder::FrameCatalog> catalog() const { return {}; }
    // Grows when the workspace may have changed from elsewhere; the pane reads
    // the open blueprint again when it moves. The default moves on every call.
    virtual uint64_t version() const;
    // The undo and redo stacks are not empty.
    virtual bool can_undo() const { return true; }
    virtual bool can_redo() const { return true; }
    // The names of a catalog source's dims, one per dim, where the source
    // carries them (a live view's); empty for one that carries none.
    virtual std::vector<std::string> dim_names(const std::string& catalog_id) const {
        (void)catalog_id;
        return {};
    }
    // Live instrument telemetry snapshot for the Node Editor (read-only;
    // empty when running on a headless mock port without a live Session).
    virtual NodeEditorLiveSnapshot live_snapshot() const {
        return {};
    }

private:
    mutable uint64_t calls_ = 0;
};

}  // namespace caliper_host
