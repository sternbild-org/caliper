#pragma once

#include "app/shell/demo_workspace.h"

#include <filesystem>
#include <functional>
#include <map>
#include <string>

namespace caliper_builder { class JobControl; }

namespace caliper_host {

// Reports what an update did with an instrument that left the bundle. The event is a short log label,
// and the detail is a path relative to the workspace.
using DemoFileNote = std::function<void(const std::string& event, const std::string& detail)>;

// done: nothing of the folder is left. partial: the delete stopped early, and the files that remain are still
// the listed ones. returned: the folder had a change, and it is back in place as the person's. stuck: the folder
// had a change and could not move back, or it could not be moved out at all, and it stays whole where it is.
enum class Settle { done, partial, returned, stuck };

// First step of resolving a folder that waits in the staging folder: whether it only holds listed files with their
// listed digests (a delete that stopped early may have removed some).
bool staged_unchanged(const std::filesystem::path& root, const std::filesystem::path& workspace, const std::string& id,
                      const std::map<std::string, std::string>& listed);

// Second step: deletes only the listed names and the three system file names, each listed file only if its digest
// still matches just before its delete. Anything else stays, and a folder that is not empty then moves back to
// instruments/<id> as the person's. Every delete goes through the pinned workspace helpers.
Settle delete_staged(const std::filesystem::path& root, const std::filesystem::path& workspace, const std::string& id,
                     const std::map<std::string, std::string>& listed, std::error_code& error);

// Whether a folder waits in the staging folder of the workspace. It only lists one folder, so any thread may call it.
bool has_staged_removals(const std::filesystem::path& root, const std::filesystem::path& workspace);

// Resolves each instrument folder that waits in the staging folder of the workspace after an update stopped in
// the middle of a delete, so that none stays behind. A folder that matches its listed digests is deleted. Any
// other folder moves back to instruments/<id>. It runs at every publish and at every start of an app that opens the
// workspace. It takes the workspace lock without a wait and does nothing if another holder has it. It hashes and
// deletes, so the app calls it from a job, not from the UI thread. Pass the workspace folder as `root` and an empty `workspace` for a folder outside the demos folder.
void resolve_demo_removals(const std::filesystem::path& root, const std::filesystem::path& workspace,
                           const DemoFileNote& on_note = {});

// Publish the bundle to <demos_root>/<demo.id>/workspace. The previous
// digest list protects local edits from replacement or removal. A caller
// that needs only the result can omit diagnostics and progress reports.
bool materialize_demo_workspace(const BuiltInDemo& demo, const std::string& demos_root,
                                std::string* workspace_out, std::string* err = nullptr,
                                const std::function<void(const std::string&)>& on_skip = {},
                                const DemoFileNote& on_note = {},
                                caliper_builder::JobControl* control = nullptr);

}  // namespace caliper_host
