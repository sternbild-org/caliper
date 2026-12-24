// Only the native host has a workspace folder for program pins.
#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include <core/session/piece_commands.h>

namespace caliper_host {

std::unique_ptr<caliper_builder::WorkspacePieces> workspace_pieces(const std::string& workspace) {
    return std::make_unique<caliper_builder::WorkspaceFolderPieces>(workspace);
}

}  // namespace caliper_host
