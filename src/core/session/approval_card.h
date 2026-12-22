#pragma once
// The presentation of the command at the instant it asks for consent.
// Neither window needs to open the current document to reconstruct the review.
#include <core/commands/command.h>
#include <core/blueprint/blueprint.h>

namespace caliper_builder {
struct OpenBlueprint;
struct RunInterpreter;
class Session;
}

namespace caliper_host {

// One changed key between two versions of a blueprint: a key of the target panel
// relative to it (options without their "options." prefix: y_log, title,
// bind.y), or of another item ("panel rows", "source metrics.catalog",
// "layout").
struct WidgetDiffLine {
    enum class Kind { changed, added, removed };
    Kind kind = Kind::changed;
    std::string key;
    std::string before;   // the old value, compact; empty when added
    std::string after;    // the new value, compact; empty when removed
};

// The changed keys of `panel` and of the rest of the blueprint, the panel's first.
// Values are compact JSON, cut at `max_value` characters. With `panel` empty
// or in neither blueprint, each changed key carries its item's name
// ("panel curves.options.y_log").
std::vector<WidgetDiffLine> widget_compact_diff(const caliper_builder::blueprint::Blueprint& before,
                                                const caliper_builder::blueprint::Blueprint& after, const std::string& panel,
                                                size_t max_value = 40);

// The keys of one new item, such as the panel of panel.create, as added
// lines: every key of its canonical JSON but its id, objects flattened to
// dotted keys, primitive and title first, then the rest in order (bind.rows,
// options.x_label).
std::vector<WidgetDiffLine> widget_item_lines(const nlohmann::json& item, size_t max_value = 40);

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(WidgetDiffLine, kind, key, before, after)

struct ApprovalCardContent {
    std::string name;     // the command
    std::string origin;   // the origin's name: agent, mcp, api
    std::string who, what, loss;
    std::string detail;                   // full unclipped detail text shown in the Details popup when !review
    std::vector<std::string> body_lines;  // explicit lines shown in the card body when !review (interpreter first for run.start)
    bool review = false;                  // the pending approval carries a diff review
    std::vector<WidgetDiffLine> diff;     // the compact diff of the review
    std::string full_diff;                // its unified diff of the canonical TOML
    std::vector<std::string> warnings;    // the validator's warnings and a rule that was not saved, "code: message"
    std::vector<std::string> panels;      // the open blueprint's panels the edit changes or removes
    // The card offers Allow once, Allow always for this session and Always
    // allow <command> (Session::approval_offers_rules()).
    bool rules = false;
    std::string rule;                     // its rule key (permission_rule_key()): "run.set_param:lr"
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ApprovalCardContent, name, origin, who, what, loss, detail, body_lines, review, diff,
                                   full_diff, warnings, panels, rules, rule)

ApprovalCardContent approval_card_content(caliper_builder::Session& session,
                                          const caliper_builder::CommandInvocation& invocation,
                                          const nlohmann::json& review);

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

}  // namespace caliper_host
