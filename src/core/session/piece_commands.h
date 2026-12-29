#pragma once
// The sources of pieces and the piece commands of
// design/programmable-graphics.md (Piece Sources, Versions and Pins, Piece
// Commands): piece.check, piece.list, piece.show, piece.save, piece.copy,
// piece.update and piece.remove.
//
// A piece comes from one of three sources. The built-in library ships
// read-only with Caliper (programs::library_files()). The workspace holds
// <workspace>/pieces/<name>/<version>/, which only these functions write: a
// name and a version are checked before any path is built, a link anywhere
// in the pieces folder is refused, and a file is opened only after its real
// path is inside <workspace>/pieces/ (piece.bad_path). The open blueprint holds
// the inline pieces in its array `piece`. A saved version never changes.
//
// The editor, the app's program host and the commands resolve a program's
// pin with resolve_pin(): piece.missing when the source lacks the piece,
// piece.hash_mismatch when its hash differs from the pinned one. Nothing
// here throws, and every function is safe from any thread.
#include <core/commands/registry.h>
#include <compute/programs/pieces.h>
#include <core/session/page_snapshot.h>    // SnapshotPiece
#include <core/session/piece_library.h>   // PieceLibrary, FoundPiece, WorkspacePieces
#include <core/blueprint/blueprint.h>
#include <core/blueprint/validate.h>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_builder {
class JobControl;

// The app's workspace pieces (piece_library.h): <workspace>/pieces/<name>/<version>/,
// read as the top of this header describes. An empty workspace has none.
class WorkspaceFolderPieces final : public WorkspacePieces {
public:
    explicit WorkspaceFolderPieces(std::string workspace);
    FoundPiece find(std::string_view name, std::optional<std::uint32_t> version) const override;

private:
    std::string workspace_;
};

// find_piece(), resolve_pin() and resolve_blueprint_pin() of piece_library.h over the
// workspace folder `workspace` (WorkspaceFolderPieces).
FoundPiece find_piece(const PieceLibrary& library, const std::string& workspace, const blueprint::Blueprint& blueprint,
                      blueprint::PieceFrom from, std::string_view name, std::optional<std::uint32_t> version);
FoundPiece resolve_pin(const PieceLibrary& library, const std::string& workspace, const blueprint::Blueprint& blueprint,
                       const blueprint::PieceRef& pin);
FoundPiece resolve_blueprint_pin(const PieceLibrary& library, const std::string& workspace, const blueprint::Blueprint& blueprint,
                            const blueprint::PieceRef& pin);

// Resolves the program's exact pin, then checks its provenance for export to a viewer.
// A refusal carries the error and no piece files.
FoundPiece resolve_viewer_piece(const PieceLibrary& library, const std::string& workspace,
                                const blueprint::Blueprint& blueprint, const blueprint::Program& program);

// A saved version of the workspace folder as the browser's instrument page receives it (page_snapshot.h):
// its piece.toml and files as the folder holds them, or, when the folder form refuses the version, that
// error alone, so that the page's memory form (MemoryWorkspacePieces) answers as the folder form does.
SnapshotPiece workspace_snapshot_piece(const std::string& workspace, const std::string& name, std::uint32_t version);

// Checks an instance against its piece and the catalog: each input bound
// once with the form of its kind and, when the catalog knows the tensor, its
// dtype and rank (piece.bad_binding), a buffer input bound to a published
// buffer of another program's piece with its layout, each parameter of the
// program a parameter of the piece (program.params_mismatch), and a panel
// when the piece draws (blueprint.missing_key).
Error check_instance(const PieceLibrary& library, const std::string& workspace, const blueprint::Blueprint& blueprint,
                     const blueprint::Program& program, const blueprint::Piece& piece, const blueprint::SourceResolver& resolver,
                     const blueprint::Piece* candidate = nullptr);

// The cameras of the scene panels (design/programmable-graphics.md, Camera):
// the programs of one panel whose pieces draw must select one camera. For
// each panel the first such program in the blueprint's order sets it, as the
// app's draw host does, and each later program of the panel that selects
// another one gives an error diagnostic program.camera_conflict at
// program[<i>].piece. A pin that does not resolve is skipped, because its
// own check reports it. blueprint.validate adds these diagnostics, thus an agent
// learns of a conflict before it applies a blueprint.
std::vector<blueprint::Diagnostic> check_panel_cameras(const PieceLibrary& library, const std::string& workspace,
                                                  const blueprint::Blueprint& blueprint);

// UI lint over a blueprint and its resolved UI pieces (docs/agents/instrument-design.md):
// reports blueprint.lint_no_continuous_link and any
// piece.ui_lint_* warnings from the blueprint's UI panels as Severity::warning
// diagnostics. blueprint.validate appends these warnings so agents see them
// before applying a blueprint.
std::vector<blueprint::Diagnostic> lint_blueprint_ui(const LuauChecks& checks, const PieceLibrary& library, const std::string& workspace,
                                                     const blueprint::Blueprint& blueprint);

// Completes program.create and program.patch of an instance, after the edit
// made `after`: resolves the pin of the program `id` (piece.missing,
// piece.hash_mismatch), writes the piece's hash into a pin without one, and
// runs check_instance(). A program whose piece draws and selects another
// camera than another program of its panel refuses the edit with
// program.camera_conflict. `args` gets the hash too, so that the journal
// replays the same pin. A program of the one-pass form passes unchanged.
Error complete_instance(const PieceLibrary& library, const std::string& workspace, blueprint::Blueprint& after,
                        const std::string& id, const blueprint::SourceResolver& resolver, nlohmann::json* args,
                        const blueprint::Piece* candidate = nullptr);

// The checks of piece.check on one piece in its JSON form: the codec, the
// name and the manifest, the files, the imports and the hash, and each pass
// composed and compiled when the composer and the compiler are in this
// build. The result has the keys of piece.check; `piece` gets the decoded
// piece. A composer that is not built yet gives a warning and no pass. An
// unknown key, a text in place of a table or a wrong value in the style of a
// plot call in ui.luau is a warning here, because a saved piece with one can draw. piece.check, piece.update and piece.save refuse it.
nlohmann::json check_piece_json(const LuauChecks& checks, const nlohmann::json& piece_json, bool headers, blueprint::Piece* piece);

// What piece.save or piece.update does, checked and worked out before anything is
// written: the new version of the workspace piece with its samples, and the open
// blueprint after the command, to install as one undo step. The review of an
// agent's command shows it, and write_piece_edit() then writes the version.
struct PieceEdit {
    Error error;
    blueprint::Blueprint after;
    nlohmann::json result = nlohmann::json::object();  // the command's result
    blueprint::Piece piece;
    std::map<std::string, std::string> samples;  // input to bytes
    std::optional<blueprint::Piece> base;        // the version that base_version names
};

// piece.save: the inline piece `name` at `version` (its newest when absent)
// goes to the workspace and leaves the blueprint's array `piece`, and each
// program that pinned it pins the workspace copy with its hash.
PieceEdit plan_piece_save(const LuauChecks& checks, const std::string& workspace, const blueprint::Blueprint& blueprint,
                          const nlohmann::json& args);

// piece.update: with base_version, each program that pins that workspace version
// pins the new one. Without it, `after` is `blueprint` as it is.
PieceEdit plan_piece_update(const LuauChecks& checks, const std::string& workspace, const PieceLibrary& library,
                            const blueprint::Blueprint& blueprint, const nlohmann::json& args,
                            const blueprint::SourceResolver& resolver);

// Writes the version of an edit without an error to the workspace.
Error write_piece_edit(const std::string& workspace, const PieceEdit& edit);

// The unified diffs of the files that differ between the base version of an
// edit and its new version, piece.toml first; empty without a base version.
std::string piece_files_diff(const PieceEdit& edit);

// Answers one piece command by the invocation's name. `blueprint` is a copy of the
// open blueprint, or empty without one; `workspace` is the workspace folder.
// piece.save is answered by the session, which installs the blueprint of
// plan_piece_save() as one undo step. Defined in piece_commands.cpp.
CommandOutput piece_command(const LuauChecks& checks, const CommandContext& context, const blueprint::Blueprint& blueprint, const std::string& workspace);
CommandOutput piece_command(const LuauChecks& checks, const CommandContext& context, const blueprint::Blueprint& blueprint, const std::string& workspace,
                            const PieceLibrary& library, bool retained_by_history = false, JobControl* control = nullptr);

}  // namespace caliper_builder
