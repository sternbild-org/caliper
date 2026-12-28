// BuilderPieceDialog keeps the selected piece, action and editable files on the frame thread.
// The pane submits commands and supplies the source after a reply.
#pragma once

#include "core/blueprint/blueprint.h"

#include <nlohmann/json.hpp>

#include <array>
#include <string>

namespace caliper_host {

enum class PieceAction { source, fork, version, remove };

class BuilderPieceDialog {
public:
    using ForkName = std::array<char, caliper_builder::blueprint::piece_limits::kNameMax + 1>;

    void select(const nlohmann::json& pin) { pin_ = pin; }
    const nlohmann::json& pin() const { return pin_; }
    void choose(PieceAction action) { action_ = action; }
    PieceAction action() const { return action_; }

    void propose_fork();
    const ForkName& fork_name() const { return fork_name_; }
    void rename_fork(const ForkName& name) { fork_name_ = name; }
    void set_source(nlohmann::json source);
    void prepare_manifest();
    const nlohmann::json& source() const { return source_; }
    const std::string& manifest() const { return manifest_; }
    void replace_file(const std::string& part, const char* text);

private:
    nlohmann::json pin_, source_;
    PieceAction action_ = PieceAction::source;
    ForkName fork_name_{};
    std::string manifest_;
};

}  // namespace caliper_host
