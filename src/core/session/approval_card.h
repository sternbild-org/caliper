#pragma once
// approval_card.h: the words of an approval card (design/acp-integration.md, Approvals and diffs for every agent):
// who asks, the command with its target, and what the command does. The card of the app window
// (app/builder/approval_cards.h) and the snapshot of a page take the same words, so that the person reads the same
// card in each window.
#include <core/commands/approval.h>
#include <core/commands/command.h>

#include <string>
#include <vector>

namespace caliper_builder {

struct OpenBlueprint;    // session.h
struct RunInterpreter;   // runner_commands.h

// The origin as a noun: "MCP agent", "Side chat", "Widget agent" (the agent
// origin with a stacked preview, which only the widget agent sends), "API",
// "Builder" or "App".
std::string approval_who(const CommandInvocation& invocation);
// The command and its target: "panel.patch · Loss and accuracy", with a
// panel's title from `open` when it has one, a source's, loader's or
// instrument's id, "layout", a file's name, or the number of steps.
std::string approval_what(const CommandInvocation& invocation, const OpenBlueprint* open);
// What a destructive command loses, as a noun phrase: "Instrument
// run42-dashboard overwritten" (the open blueprint's instrument when the call names
// none), "Loader rows deleted", "Tables of loader rows replaced", "2 steps
// undone"; "" for a command that loses nothing.
std::string approval_loss(const CommandInvocation& invocation,
                          const OpenBlueprint* open = nullptr);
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
std::string approval_run_text(const CommandInvocation& invocation, const std::string& script,
                              const RunInterpreter* interpreter = nullptr);

struct ApprovalCardText {
    std::string who, what, loss;
    std::string detail;                   // full unclipped detail text shown in the Details popup when !review
    std::vector<std::string> body_lines;  // explicit lines shown in the card body when !review (interpreter first for run.start)
};

// The words of the card of a waiting approval. `open` is the open blueprint, null for none, and `script` the script
// that a run command acts on, empty for none.
ApprovalCardText approval_card_text(const PendingApproval& approval, const OpenBlueprint* open, const std::string& script);

}  // namespace caliper_builder
