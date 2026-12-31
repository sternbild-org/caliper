#pragma once

#include "app/api/command_gateway.h"
#include "app/shell/demo_workspace.h"
#include <core/jobs/job_system.h>
#include <core/session/runner_commands.h>
#include <core/blueprint/blueprint.h>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

namespace caliper_host {

class AppSession;
class SavePrompt;

struct PreparedDemo {
    BuiltInDemo demo;
    caliper_builder::blueprint::Blueprint capture;
    std::string workspace, error;
    std::vector<std::pair<std::string, std::string>> notes;
    std::string instrument, stream;
    bool mnist_script = false;
    bool cancelled = false;
};

// The frame owns the request. The worker owns its result until the job ends.
// Starts of the same demo share one job. The last request selects the destination.
class DemoPreparation {
public:
    JobSystem::Submission start(JobSystem& jobs, const BuiltInDemo& demo, const std::string& root,
                                const std::string& instrument = {}, const std::string& stream = {},
                                bool mnist_script = false);
    bool opening() const { return result_ != nullptr; }
    // The result of the ended job before take(). Null while the job runs.
    const PreparedDemo* finished(const JobSystem& jobs) const;
    // The person kept the open workspace. The result then ends as one of a cancelled job.
    void refuse() { if (result_) result_->cancelled = true; }
    std::optional<PreparedDemo> take(const JobSystem& jobs);
    void discard(JobSystem& jobs);

private:
    std::uint64_t job_ = 0;
    std::string demo_id_;
    std::string instrument_, stream_;
    bool mnist_script_ = false;
    std::shared_ptr<PreparedDemo> result_;
};

// The frame thread borrows the navigation fields until the person answers
// the save prompt. Cancel leaves the current document unchanged and runs `dropped`.
void request_demo_workspace(SavePrompt& prompt, const std::string& current, const BuiltInDemo& demo,
                            std::function<void()> launch, std::function<void()> dropped = nullptr);

// The old session stays open while the demo files are prepared. Call this before the close. True while the close must
// wait: a question is open, or the document has a change that the person did not answer for, and this call asks.
// False for a result that ends the preparation without a close.
bool demo_needs_answer(SavePrompt& prompt, AppSession& app, const std::string& current, const PreparedDemo& result,
                       std::function<void()> dropped);

struct DemoNavigation {
    std::string& pending_document;
    caliper_api::CommandSource& source;
    bool& pending_mnist_script_open;
    bool& opening;
    bool mnist_script_launch;
};

void open_demo_document(SavePrompt& prompt, const BuiltInDemo& demo, const std::string& requested,
                        DemoNavigation navigation, std::function<void()> resume);

// Validates workspace pieces, chooses unused run ids, and updates the
// instruments' run bindings. capture holds the live compute programs of
// every instrument that shares a run, for capture before a view opens.
bool prepare_demo_launch(BuiltInDemo& demo, const std::string& workspace,
                         caliper_builder::blueprint::Blueprint* capture, std::string* error);

// The script, its shipped digest and the arguments at the press of the run control. The command queue starts the
// run later, and start_demo_run() compares them with the current demo before it starts a child.
struct DemoRunProof {
    std::string script, digest;
    std::vector<std::string> args;
};
DemoRunProof demo_run_proof(const BuiltInDemo& demo, const std::string& workspace);

// Starts the run of the built-in demo at the press of the run control in the page bar (demo_run_choice()), with
// no card, because the press is the person's own. The open of a demo starts no run. The run starts only when all
// of these hold:
//   - the demo is built in (an installed demo starts no run here);
//   - the demo has the script, the digest and the arguments of `proof`;
//   - the workspace copy of the run script has the same bytes as the app's own copy (shipped_run_script_unchanged);
//   - no run of the demo is live (starting, running or paused).
// The start passes RunStartRequest::shipped, with the script and the arguments of the app's demo.toml. A run that
// ended (finished, exited, failed or stopped) does not stop a new start, and the earlier run keeps its folder
// and its entry in the run list. A changed, missing or linked script starts nothing and raises nothing;
// DemoScriptCheck::notice() tells the pages to say so. A refused start sets `error`. `started_id` names only a
// newly created child. `selected_id` names the run that the press uses, including an existing compatible run.
void start_demo_run(const BuiltInDemo& demo, const std::string& workspace,
                    caliper_builder::ModelRunner& runner, const DemoRunProof& proof, std::string* error = nullptr,
                    std::string* started_id = nullptr, std::string* selected_id = nullptr);

// True when the built-in demo's run script in `workspace` is a regular file inside it with the same bytes
// as the app's own copy of the script. A missing, linked or edited script is the person's own.
bool shipped_run_script_unchanged(const BuiltInDemo& demo, const std::string& workspace);

// Whether a run of `script` with `args` is the run of the built-in demo: its script and its arguments, with the bytes
// of the app's own copy in the workspace.
bool is_shipped_run(const BuiltInDemo& demo, const std::string& workspace, const std::string& script,
                    const std::vector<std::string>& args);

// Whether the demo's workspace exists and its run script is not the shipped one (changed, missing or linked).
// It reads the two files again only when the size, the time or the kind of one of them changed since the
// last call for the same demo, so a page may ask in every frame.
class DemoScriptCheck {
public:
    bool changed(const BuiltInDemo& demo, const std::string& workspace);
    // The note for the pages while no run is attached, "" otherwise: kDemoScriptChangedNotice when the built-in
    // demo's script was changed, and kInstalledDemoNotice with the script's path for an installed demo that has a
    // run. A run that the person starts with Python and the app attaches to clears it.
    std::string notice(const BuiltInDemo& demo, const std::string& workspace, bool run_attached);
    // The title of that note as a page notice.
    static std::string notice_title(const BuiltInDemo& demo);

private:
    struct Entry {
        std::string key;
        bool changed = false;
    };
    std::map<std::string, Entry> cache_;
};

// What the run control of the instrument page offers: the first run in the workspace (`first`), or the demo's run
// after each run of the list ended (`again`: finished, failed, stopped or exited). It is `none` while any run is
// live, for an installed demo, and when the workspace copy of the script is not the shipped one. `runs` is the
// runner's list, which holds the runs of this app process and the attached run of the person.
enum class DemoRunChoice { none, first, again };
DemoRunChoice demo_run_choice(const BuiltInDemo& demo, const std::string& workspace,
                              const std::vector<caliper_builder::RunEntry>& runs,
                              DemoScriptCheck& script_check);

// What the start screen and the instrument say when the script was changed.
inline constexpr char kDemoScriptChangedNotice[] =
    "The demo script was changed. Caliper App starts only the shipped script. "
    "Run your script with Python, and Caliper App attaches to it.";

// What they say for an installed demo, whose run the app never starts. The notice adds the path of the demo's script.
inline constexpr char kInstalledDemoNotice[] =
    "Caliper App starts only the shipped MNIST demo. Run this demo's script with Python, "
    "and Caliper App attaches to it.";

// Starts only forks whose schedule appeared in an approved parent card.
// Each schedule gets one attempt. Returns an error for Activity, if any.
std::string advance_demo_forks(const BuiltInDemo& demo, caliper_builder::ModelRunner& runner,
                               std::set<std::string>& attempted);

}  // namespace caliper_host
