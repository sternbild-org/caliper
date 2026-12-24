#pragma once
// ============================================================================
// approval_strip.h: the strip of the approval cards, which each window of a
// session draws: the cards as they show, their layout as plain rectangles, the
// strip itself and the mark of a panel that a waiting edit changes. It reads
// its cards from an ApprovalCardList and gives the person's decisions back to
// it, so it knows no session and no connection. The app's list is
// ApprovalCards (app/builder/approval_cards.h), over the session's pending
// approvals. The list of a browser page is PageApprovalCards
// (page_approval_cards.h), over the snapshot of the session.
//
// Built only with CALIPER_WITH_BUILDER. The drawing runs on the frame thread
// inside an ImGui frame; the layout needs no window.
// ============================================================================
#include "runtime/blueprint_runtime/diff_line.h"
#include "runtime/blueprint_runtime/layout_rect.h"

#include <core/commands/command.h>
#include <core/session/approval_card.h>

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace caliper_host {

// ---- one card -----------------------------------------------------------------------------

enum class ApprovalState { waiting, deciding, approved, denied, conflict, failed, withdrawn };
const char* approval_state_tag(ApprovalState state);   // "APPROVED", ...; "" while waiting

struct ApprovalCard : caliper_builder::ApprovalCardText {
    std::string id;       // the approval id
    std::string name;     // the command
    std::string origin;   // the origin's name: agent, mcp, api
    bool review = false;                  // the pending approval carries a diff review
    std::vector<WidgetDiffLine> diff;     // the compact diff of the review
    std::string full_diff;                // its unified diff of the canonical TOML
    std::vector<std::string> warnings;    // the validator's warnings and a rule that was not saved, "code: message"
    std::vector<std::string> panels;      // the open blueprint's panels the edit changes or removes
    ApprovalState state = ApprovalState::waiting;
    // The card offers Allow once, Allow always for this session and Always
    // allow <command> (Session::approval_offers_rules()).
    bool rules = false;
    caliper_builder::CommandInvocation invocation;   // the parked call, whose command a rule names
    std::string rule;                     // its rule key (permission_rule_key()): "run.set_param:lr"
    std::string error;                    // conflict, failed: the command's error code
    std::string message;                  // conflict, failed: why, in the session's words
    double decided_at = 0.0;              // when the card learnt its outcome
    // The approved command did not run. The card stays with the reason until the person's next press or the next card.
    bool refused() const { return state == ApprovalState::conflict || state == ApprovalState::failed; }
};

// Wraps `text` into lines whose widths measured by `measure_width` fit within
// `max_width`, breaking at spaces first and on UTF-8 codepoint boundaries when
// a single token exceeds `max_width`. Preserves every non-break character.
std::vector<std::string> wrap_card_text(const std::string& text, float max_width,
                                        const std::function<float(const std::string&)>& measure_width);

// ---- the list ------------------------------------------------------------------------------

// The cards that a strip shows, and where its buttons send the person's decisions. A decision
// gives false when the card is not waiting, and allow_always() also when the card offers no rule.
class ApprovalCardList {
public:
    static constexpr double kKeepDecided = 2.0;   // seconds a decided card stays, with its outcome

    virtual ~ApprovalCardList() = default;
    virtual bool approve(const std::string& id) = 0;
    virtual bool deny(const std::string& id) = 0;
    // Allow always for this session (`saved` false) or Always allow (true):
    // the rule is added for the card's own command, then the card is approved.
    virtual bool allow_always(const std::string& id, bool saved) = 0;

    // Drops a refused card, whose reason the person has seen.
    void close_refused(const std::string& id);

    // The waiting cards, oldest first, then the decided ones still kept.
    const std::vector<ApprovalCard>& cards() const { return cards_; }
    const ApprovalCard* find(const std::string& id) const;
    size_t waiting() const;   // waiting or deciding
    // The oldest waiting card whose edit changes the panel, for its mark.
    const ApprovalCard* card_for_panel(const std::string& panel_id) const;

protected:
    // The approvals of a session at one time.
    struct Approvals {
        std::vector<std::string> waiting;   // their IDs, oldest first
        std::function<ApprovalCard(std::size_t index)> card;   // the card of waiting[index]
        // How an approval that waits no longer ended, null when the session withdrew it.
        std::function<std::optional<caliper_builder::CommandResult>(const std::string& id)> outcome;
    };
    // Adds a card for each new approval, and gives each card that waits no longer its outcome.
    void update(const Approvals& approvals, double now);
    // The outcome of a card from the answer of its command, null when the session withdrew the approval.
    void settle(ApprovalCard& card, const std::optional<caliper_builder::CommandResult>& result, double now);
    // The decision on a card did not count, thus the card waits again and says why.
    void decision_refused(const std::string& id, const std::string& why);
    // Drops each decided card that the person had the time to see. A refused card stays (close_refused()).
    void drop_decided(double now);
    // Takes a card that waits. The refused cards go, because the person has a new card to read.
    void add(ApprovalCard card);
    // What happened to a card, for a log.
    virtual void line(const ApprovalCard& card, const std::string& detail) {
        (void)card;
        (void)detail;
    }

    std::vector<ApprovalCard> cards_;
};

// ---- the layout ---------------------------------------------------------------------------

// The sizes of the strip, which grow with the text scale.
struct ApprovalLayoutMetrics {
    float line = 20;          // a header, diff, warning or outcome line
    float pad = 8;            // around the strip's content and inside a card
    float gap = 6;            // between cards, between rows and between buttons
    float button = 22;        // a button's height
    float button_pad = 10;    // inside a button, left and right
    float min_card = 340;     // the narrowest card before the next folds into "+N"
    float max_card = 620;     // the widest card
    int max_diff_lines = 4;   // compact lines before the rest fold into "+N"
    float max_share = 0.4f;   // of the window's height, the most the strip takes
    static ApprovalLayoutMetrics for_text_scale(float s);
};

// What one card needs, for the layout.
struct ApprovalCardShape {
    std::string who;          // the origin as a noun, drawn as a tag
    bool review = false;      // diff lines and the Diff button
    int diff_lines = 0;
    bool warnings = false;
    std::vector<std::string> warning_texts; // full warning lines for wrapped layout sizing
    bool decided = false;     // an outcome line and no buttons
    std::string message;      // the reason under the outcome line of a refused card
    bool rules = false;       // a row of the two rule answers above the buttons
    std::string what_command; // the rule key a rule names, for the rule labels (permission_rule_key())
    bool details = false;     // full details popup button ("Details") when !review
    int body_lines = 1;       // body lines when !review (1 by default; multi-line for run.start)
};

struct ApprovalLayoutInput {
    float width = 0;          // the strip's width: the window's
    float window_h = 0;       // the window's height
    float max_height = 0;     // a lower bound than max_share, or 0 (ApprovalStripHeight)
    float fill_height = 0;    // a strip kept taller than it needs: the cards fill it, or 0
    int waiting = 0;          // the count beside the label when more than one waits
    std::vector<ApprovalCardShape> cards;   // in order, oldest first
};

struct ApprovalCardLayout {
    WidgetRect card;          // the card's well
    WidgetRect who;           // the origin's tag
    WidgetRect what;          // the command and its target
    WidgetRect body;          // the compact diff, the loss or the outcome
    int diff_shown = 0;       // compact lines shown; the rest fold into "+N"
    bool diff_folded = false;
    WidgetRect warnings;      // the warnings, or the reason of a refused card; empty when none or no room
    WidgetRect approve, deny, diff;   // the buttons; empty when decided (diff: Diff for review, Details for detail card)
    WidgetRect session, always;       // the rule answers, a row above; empty without rules
};

struct ApprovalStripLayout {
    float height = 0;          // the strip's height; 0 with no card
    WidgetRect label;          // "Approvals", with the count under it; empty when there is no room
    WidgetRect count;          // the count; empty with one card waiting
    WidgetRect more;           // "+N", the cards that do not fit; empty when all fit
    int hidden = 0;
    std::vector<ApprovalCardLayout> cards;   // the shown cards, oldest first
};

// Lays the strip out in (0, 0, width, height). Across: the label, then as
// many cards as fit at their minimum width side by side, the rest folded
// into "+N" at the right end; as the window narrows the label goes first,
// and one card always shows. Down: one row for the header, the body, a row
// for the warnings when a shown card has any, and the buttons; the strip
// takes at most max_share of the window's height, and as it shrinks the
// compact lines past the first fold, then the warnings row goes.
ApprovalStripLayout layout_approval_strip(const ApprovalLayoutInput& in, const ApprovalLayoutMetrics& m,
                                          const WidgetMeasure& measure);

// The labels of a card's answers: "Approve" or, with rules, "Allow once";
// "Allow always for this session"; "Always allow <command>". A rule key with
// a target names it (design/instruments.md, Approval Card): for
// "run.set_param:lr", "Allow changes of lr for this session" and "Always
// allow changes of lr"; for "run.action:save", "Allow action save for this
// session" and "Always allow action save"; for "intervene.set:head",
// "Allow interventions on head for this session"; for
// "intervene.clear:head", "Always allow clearing the interventions on head".
const char* approval_approve_label(bool rules);
const char* approval_session_label();
std::string approval_session_label(const std::string& rule);
std::string approval_always_label(const std::string& rule);

// The label of the detail popup button ("Diff", "Details", or "" when none).
const char* approval_detail_label(bool review, bool details);

// The layout input of the cards for a window.
ApprovalLayoutInput approval_layout_input(const ApprovalCardList& cards, float width, float window_h);

// The strip's height while it is open: a taller one is taken after it has
// been asked for during JobsTrayPresence::kOpenDelay, a lower one after
// kCloseDelay, so the panes move only after the strips' usual delays.
class ApprovalStripHeight {
public:
    float update(double now, bool open, float need);
    float height() const { return height_; }

private:
    float height_ = 0;
    float asked_ = 0;
    double asked_since_ = -1.0;
};

// ---- the strip -----------------------------------------------------------------------------

// The strip at the window's bottom edge, drawn with ImGui in the house style, and the panel mark.
class ApprovalStrip {
public:
    explicit ApprovalStrip(ApprovalCardList& cards);   // the list outlives the strip
    ~ApprovalStrip();
    ApprovalStrip(const ApprovalStrip&) = delete;
    ApprovalStrip& operator=(const ApprovalStrip&) = delete;

    // Once per frame, after the list took its cards: whether the strip is open.
    void frame(double now);
    // A press of the person anywhere in the window closes the refused cards that the last draw showed.
    void draw();
    // Marks the panel that a waiting edit changes: the title its strip shows,
    // its rectangle and its title strip's height (0 for a tab).
    void mark_panel(const std::string& panel_id, const std::string& title, float x, float y, float w, float h,
                    float strip);
    // Points at an approval's card for a moment with a bronze outline.
    void point_to(const std::string& approval_id);
    // How many waiting cards the strip drew at its full height in its last
    // frame: 0 while it is closed, still opening or growing.
    int shown_waiting() const;
    // The places of the cards that the last draw showed, "approval:<id>", and of the buttons of a waiting one,
    // "approval:<id>:approve", ":deny" and ":details", in the window.
    const std::map<std::string, WidgetRect>& items() const;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace caliper_host
