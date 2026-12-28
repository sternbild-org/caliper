#pragma once
// ============================================================================
// Demo discovery and file selection. The caller owns the result. The scan
// runs on the caller's thread and reports invalid paths through err.
// ============================================================================
#include <filesystem>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "cli/cli_demo.h"

namespace caliper_host {

struct BuiltInDemo {
    std::string id;
    std::string title;
    std::string summary;
    std::string default_instrument;
    std::string source_dir;
    std::vector<std::string> python_features;
    std::string run_script;
    std::vector<std::string> run_args;
    // Display names read from <source_dir>/instruments/*/*.caliper.toml
    // ([instrument].name), with default_instrument ordered first.
    std::vector<std::string> part_names;
    std::vector<std::string> part_questions;   // One per display name, empty without a guide.
    std::vector<std::string> part_ids;   // Workspace folder IDs in the same project order.
    // External installations use the same workspace and launch path.
    std::string demo_dir;
    std::string python;
    std::vector<std::pair<std::string, std::string>> environment;
    std::vector<DemoRunSpec> runs;
    std::string status;
    std::string launch_note;
    bool launchable = true;
    bool update_required = false;
};

// True when `id` is a non-empty path-safe identifier of at most 64 ASCII
// characters in [a-z0-9_-].
bool is_valid_demo_id(const std::string& id);

// The instrument that a launch without a named instrument opens: default_instrument when the demo has a folder
// of that name, else the first instrument in tab order (an edited demo.toml may still name an instrument that an
// update renamed or removed), else default_instrument unchanged when the demo lists no instrument.
std::string demo_start_instrument(const BuiltInDemo& demo);

// Scans <examples_root>/*/demo.toml (validating caliper_demo == 1 and safe id),
// reads instrument names from <source_dir>/instruments/*/*.caliper.toml, and
// returns built-in demos sorted by title (then id). Skips symlinks and invalid
// manifests cleanly.
std::vector<BuiltInDemo> discover_builtin_demos(const std::string& examples_root);

// Reads receipts and environment files without Python or Git subprocesses.
// Includes unavailable catalog entries for the Projects status display.
std::vector<BuiltInDemo> discover_external_demos(const std::string& demos_root,
                                                const std::vector<DemoSpec>& catalog);
std::vector<std::string> installed_demo_instrument_dirs(const std::vector<BuiltInDemo>& demos);

// Relative paths keep a demo inside its source folder. Empty folders matter
// because a workspace can contain an instrument or piece folder without files.
struct DemoFiles {
    std::set<std::filesystem::path> files, folders;
};

// Check both paths and create the demos root if this is the first install.
// Leave the caller's selection intact if any source check fails.
bool collect_demo_files(const BuiltInDemo& demo, const std::string& demos_root, DemoFiles& bundle, std::string* err);

}  // namespace caliper_host
