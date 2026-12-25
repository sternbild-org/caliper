// SessionBuilderPort connects the pane to the session queue and its frame snapshots.
// The frame thread owns the callbacks. The session outlives the port and returns command errors in replies.
#pragma once

#include "app/builder/builder_port.h"
#include "app/builder/node_editor_live.h"
#include "core/blueprint/validate.h"
#include "core/commands/command.h"
#include "core/session/frame_snapshot.h"
#include "core/session/session.h"

#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace caliper_host {

class SessionBuilderPort : public BuilderPort {
public:
    SessionBuilderPort(caliper_builder::Session& session, std::function<bool()> busy = {},
                       std::function<uint64_t()> version = {});
    bool ready() const override;
    std::future<caliper_builder::CommandResult> submit(caliper_builder::CommandInvocation inv) override;
    std::future<caliper_builder::CommandResult> submit_edits(
        std::vector<caliper_builder::CommandInvocation> edits) override;
    bool history_job_open() const override;
    std::optional<caliper_builder::OpenBlueprint> open_blueprint() const override;
    caliper_builder::blueprint::SourceResolver resolver() const override;
    std::shared_ptr<const caliper_builder::FrameCatalog> catalog() const override;
    uint64_t version() const override;
    bool can_undo() const override;
    bool can_redo() const override;
    std::vector<std::string> dim_names(const std::string& catalog_id) const override;
    NodeEditorLiveSnapshot live_snapshot() const override;
    // Where dim_names() reads the names: the app's live views
    // (AppProviders::dim_names()); none without it.
    void set_dim_names(std::function<std::vector<std::string>(const std::string&)> names) { names_ = std::move(names); }
    caliper_builder::Session& session() { return session_; }

private:
    caliper_builder::Session& session_;
    std::function<bool()> busy_;
    std::function<uint64_t()> version_;
    std::function<std::vector<std::string>(const std::string&)> names_;
};

}  // namespace caliper_host
