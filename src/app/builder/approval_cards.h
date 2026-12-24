#pragma once
// ============================================================================
// approval_cards.h: the approval cards (design/acp-integration.md, Approvals
// and diffs for every agent; design/command-layer.md, Approval). An agent's
// command that needs the person's approval is parked by the command layer:
// a destructive command from agent, mcp or api, and, with review on (the
// default for agent and mcp), an edit of the open blueprint, which carries its
// diff. The caller gets the ID at once. The approval stays open until a
// decision, cancellation or session close.
//
// One card per pending approval says who asks (the origin as a noun: MCP
// agent, Side chat, Widget agent, API), what (the command and its target,
// "panel.patch · Loss and accuracy"), the review when there is one (the
// compact diff of diff_card.h, as the inline surface draws it: the changed
// keys with their old and new values, the validator's warnings, and the full
// unified diff on demand), or what a destructive command loses as a noun
// phrase ("Instrument run42-dashboard overwritten"), and two actions, Approve and Deny. Both go through the
// session's queue (CommandQueue::approve() and deny()), whose decision runs
// at the next drain on the frame thread. Each command gets its own review,
// including commands that share an undo step.
//
// Where they sit. A strip at the window's bottom edge, above the jobs tray,
// on every page: it takes its own space as the tray does (a viewport side
// bar, work_area.h), so it covers no panel, and it comes and goes with the
// tray's delays (JobsTrayPresence), so the panes do not jump; its height
// changes while it is open only after the same delays. The cards stand side
// by side, oldest first. Cards that do not
// fit fold into "+N" at the right end, which lists them all. On the blueprint
// page, a panel that a waiting edit changes carries a REVIEW mark in its
// title strip. A decided card stays in the strip for a moment with its
// outcome (APPROVED, DENIED, TIMED OUT, CONFLICT, FAILED). Approve and Deny
// have no keys, so that no keystroke meant for another pane decides.
//
// Three parts, so that each is tested without a window:
//   - ApprovalCards reads the session snapshot and follows approval events.
//     It gets private details only when the registry is free, and it writes
//     an Activity line for each request and answer.
//   - The strip (runtime/blueprint_runtime/approval_strip.h), which each window
//     of a session draws: its cards as plain rectangles, computed without ImGui
//     from text widths the caller measures, with minimums that grow with the
//     text scale, and the strip and the panel mark drawn in the house style.
//   - ApprovalTray, the app's part, which joins the two. The side chat will
//     draw the same cards in its pane, so nothing here depends on a page.
//
// A test-only way to decide: a hidden app (--hidden) whose environment names
// a file in CALIPER_TEST_APPROVALS reads decisions from it, one line each,
// "approve <command> [<origin>]" or "deny <command> [<origin>]", or, for a
// card that offers rules, "session <command> [<origin>]" (Allow always for
// this session) or "always <command> [<origin>]" (Always allow), applied to
// the oldest waiting card that matches through the same path as the buttons.
// The app reads the variable only when hidden; nothing over Caliper API or
// MCP can decide, so an agent cannot approve its own request.
//
// The app's part is declared in every build; without CALIPER_WITH_BUILDER it
// does nothing. The rest is built only with the builder. Frame thread only.
// ============================================================================
#include <functional>
#include <memory>
#include <ostream>
#include <string>

namespace caliper_builder {
class Session;
struct ApprovalList;
}

namespace caliper_host {

// ---- the app's part -----------------------------------------------------------------------

class ApprovalTray {
public:
    struct Hooks {
        // One Activity line (WHEN / EVENT / OBJECT / DETAIL).
        std::function<void(const std::string& event, const std::string& object, const std::string& detail)> log;
        std::ostream* err = nullptr;   // the [approval] lines; standard error when null
        // CALIPER_TEST_APPROVALS, which the app passes only when hidden.
        std::string decisions;
    };

    ApprovalTray();
    ~ApprovalTray();
    ApprovalTray(const ApprovalTray&) = delete;
    ApprovalTray& operator=(const ApprovalTray&) = delete;

    void start(Hooks hooks);
    // Once per frame, after the session's queue has drained and before the
    // pages draw. A caller can defer a refresh while its source is busy.
    void frame(caliper_builder::Session* session, bool busy, double now);
    // The strip, from the jobs tray's draw (JobsTray::set_next_strip()), so
    // that it lands above the tray on every page.
    void draw_strip();
    // The blueprint page's overlay of each shown panel, in the panel's own window
    // after its content (BlueprintPage::set_panel_overlay()): the title its strip
    // shows, its rectangle and its title strip's height (0 for a tab).
    // Marks the panel a waiting edit changes.
    void mark_panel(const std::string& panel_id, const std::string& title, float x, float y, float w, float h,
                    float strip);
    // Points at an approval's card for a moment with a bronze outline: the
    // side chat's row of a waiting command (side_chat.h) calls it.
    void point_to(const std::string& approval_id);
    // Before the session closes: the cards go, and nothing is read again.
    void close();
    // How many waiting cards the strip drew at its full height in its last
    // frame: 0 while it is closed, still opening or growing. The hidden app's
    // input script waits on it (blueprint_ui_driver.h, `cards`), so that a capture
    // of a card does not depend on the strip's delays.
    int shown_waiting() const;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace caliper_host

#if CALIPER_WITH_BUILDER

#include "runtime/blueprint_runtime/approval_strip.h"

#include <core/commands/approval.h>
#include <core/commands/command.h>
#include <core/blueprint/blueprint.h>

#include <cstdint>
#include <deque>
#include <future>
#include <map>
#include <optional>
#include <vector>

namespace caliper_builder {
struct OpenBlueprint;   // session/session.h
struct RunInterpreter;  // session/runner_commands.h
}  // namespace caliper_builder

namespace caliper_host {

// ---- one card -----------------------------------------------------------------------------

// The origin as a noun: "MCP agent", "Side chat", "Widget agent" (the agent
// origin with a stacked preview, which only the widget agent sends), "API",
// "Builder" or "App".
std::string approval_who(const caliper_builder::CommandInvocation& invocation);
// The command and its target: "panel.patch · Loss and accuracy", with a
// panel's title from `open` when it has one, a source's, loader's or
// instrument's id, "layout", a file's name, or the number of steps.
std::string approval_what(const caliper_builder::CommandInvocation& invocation, const caliper_builder::OpenBlueprint* open);
// What a destructive command loses, as a noun phrase: "Instrument
// run42-dashboard overwritten" (the open blueprint's instrument when the call names
// none), "Loader rows deleted", "Tables of loader rows replaced", "2 steps
// undone"; "" for a command that loses nothing.
std::string approval_loss(const caliper_builder::CommandInvocation& invocation,
                          const caliper_builder::OpenBlueprint* open = nullptr);
// The card text of a run command (design/instruments.md, Approval Card): the
// change in one line and the running script it acts on, such as "Set
// parameter lr to 0.001 in train.py. The change applies at the next step.";
// "the attached script" when `script` is empty. For the model runner's
// run.start, run.fork and run.stop (design/hosted-runs.md, Review Card): the
// script, its arguments and its parameters; the parent and the parameters of
// a fork, with `script` the parent's; the run and the limit of a stop. For
// intervene.set and intervene.clear (design/gpu-programs.md, Intervention
// Effect): "Ablate blocks.0.attn#3 in train.py from the next step.", "Clear
// the interventions on blocks.0.attn#3 in train.py at the next step." and,
// with all true, "Clear every intervention in train.py at the next step."
// "" for any other command.
std::string approval_run_text(const caliper_builder::CommandInvocation& invocation, const std::string& script,
                              const caliper_builder::RunInterpreter* interpreter = nullptr);

// The compact lines of a unified diff of canonical TOML, for a review whose
// edit no longer applies to the open blueprint: a removed and an added line of the
// same key pair up as a change.
std::vector<WidgetDiffLine> approval_diff_from_unified(const std::string& diff, size_t max_value = 40);

// ---- where the cards come from -------------------------------------------------------------

// Where the cards read the approvals that wait for the person and send the person's decisions.
// The in-process form, SessionApprovals, reads the app's session; another form can read them
// over a connection. Frame thread.
class ApprovalSource {
public:
    virtual ~ApprovalSource() = default;
    // A new snapshot or an approval event since the last frame.
    virtual bool changed() = 0;
    // The approvals that wait now (CommandRegistry::pending_approvals()).
    virtual std::vector<caliper_builder::PendingApproval> pending() = 0;
    // The card of a waiting approval, with what it shows.
    virtual ApprovalCard card(const caliper_builder::PendingApproval& approval) = 0;
    // How a decided approval ended (CommandQueue::approval_outcome()).
    virtual std::optional<caliper_builder::CommandResult> outcome(const std::string& id) = 0;
    // The person's decision (CommandQueue::approve() and deny()).
    virtual std::future<caliper_builder::CommandResult> decide(const std::string& id, bool approve) = 0;
    // A rule for the parked command, for this session or saved (Session::allow_always()).
    virtual std::future<caliper_builder::CommandResult> allow_always(
        const ApprovalCard& card, bool saved, std::function<void(const caliper_builder::Error&)> recorded) = 0;
};

// The in-process form: the app's session.
class SessionApprovals final : public ApprovalSource {
public:
    explicit SessionApprovals(caliper_builder::Session& session) : session_(session) {}
    bool changed() override;
    std::vector<caliper_builder::PendingApproval> pending() override;
    ApprovalCard card(const caliper_builder::PendingApproval& approval) override;
    std::optional<caliper_builder::CommandResult> outcome(const std::string& id) override;
    std::future<caliper_builder::CommandResult> decide(const std::string& id, bool approve) override;
    std::future<caliper_builder::CommandResult> allow_always(
        const ApprovalCard& card, bool saved, std::function<void(const caliper_builder::Error&)> recorded) override;

private:
    caliper_builder::Session& session_;
    std::shared_ptr<const caliper_builder::ApprovalList> approvals_;
};

// ---- the logic ----------------------------------------------------------------------------

class ApprovalCards final : public ApprovalCardList {
public:
    struct Hooks {
        std::function<void(const std::string& event, const std::string& object, const std::string& detail)> log;
        std::ostream* err = nullptr;
    };
    static constexpr double kKeepDecided = 2.0;    // seconds a decided card stays, with its outcome

    ApprovalCards();
    explicit ApprovalCards(Hooks hooks);

    // The test-only decisions file (CALIPER_TEST_APPROVALS); "" reads none.
    void set_decisions(const std::string& path);

    // Once per frame on the frame thread: the session (null: none open),
    // whether a long command holds its registry, and a monotonic time in
    // seconds. Read the private review only when the registry is free.
    void sync(caliper_builder::Session* session, bool busy, double now);
    // As sync(), over any source of approvals (null: none).
    void sync_source(ApprovalSource* source, bool busy, double now);
    // Drops every card, without Activity lines (the session closed).
    void clear();

    // The person's decisions, through the session's queue.
    bool approve(const std::string& id) override;
    bool deny(const std::string& id) override;
    bool allow_always(const std::string& id, bool saved) override;

private:
    void read_pending(ApprovalSource& s, double now);
    void settle(ApprovalSource& s, ApprovalCard& card, double now);
    void apply_decisions();
    bool decide(const std::string& id, bool approve);
    bool decide_rule(const std::string& id, bool saved);
    void line(const ApprovalCard& card, const std::string& detail);

    Hooks hooks_;
    caliper_builder::Session* session_ = nullptr;
    std::unique_ptr<ApprovalSource> owned_;   // sync(): the session's form
    ApprovalSource* source_ = nullptr;
    std::map<std::string, std::future<caliper_builder::CommandResult>> decisions_made_;
    // The decisions file: its path, how much was read, and the lines not
    // applied yet because no card matched.
    std::string decisions_path_;
    std::uintmax_t decisions_read_ = 0;
    std::deque<std::string> decisions_waiting_;
};

}  // namespace caliper_host

#endif  // CALIPER_WITH_BUILDER
