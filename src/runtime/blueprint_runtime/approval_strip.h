#pragma once
// The strip reads the review captured at the request. Each window supplies
// the current cards and submits each decision to its own session connection.
#include "core/session/approval_card.h"
#include "runtime/blueprint_runtime/layout_rect.h"

#include <memory>

namespace caliper_host {

enum class ApprovalState { waiting, deciding, approved, denied, conflict, failed, withdrawn };
const char* approval_state_tag(ApprovalState state);   // "APPROVED", ...; "" while waiting

struct ApprovalCard : ApprovalCardContent {
    std::string id;       // the approval id
    ApprovalState state = ApprovalState::waiting;
    caliper_builder::CommandInvocation invocation;   // the parked call, whose command a rule names
    std::string error;                    // conflict, failed: the command's error code
    double decided_at = 0.0;              // when the card learnt its outcome
};

// Wraps `text` into lines whose widths measured by `measure_width` fit within
// `max_width`, breaking at spaces first and on UTF-8 codepoint boundaries when
// a single token exceeds `max_width`. Preserves every non-break character.
std::vector<std::string> wrap_card_text(const std::string& text, float max_width,
                                        const std::function<float(const std::string&)>& measure_width);

class ApprovalList {
public:
    virtual ~ApprovalList() = default;
    virtual bool approve(const std::string& id) = 0;
    virtual bool deny(const std::string& id) = 0;
    virtual bool allow_always(const std::string& id, bool saved) = 0;

    // The waiting cards, oldest first, then the decided ones still kept.
    const std::vector<ApprovalCard>& cards() const { return cards_; }
    const ApprovalCard* find(const std::string& id) const;
    size_t waiting() const;   // waiting or deciding
    // The oldest waiting card whose edit changes the panel, for its mark.
    const ApprovalCard* card_for_panel(const std::string& panel_id) const;

protected:
    std::vector<ApprovalCard> cards_;
};

class ApprovalStrip {
public:
    explicit ApprovalStrip(ApprovalList& cards);
    ~ApprovalStrip();
    void frame(double now);
    void draw_strip();
    int shown_waiting() const;
    // The buttons that accept input in the current frame, in viewport coordinates.
    struct Buttons {
        std::string id;
        WidgetRect approve, deny;
    };
    const std::vector<Buttons>& buttons() const;
    void point_to(const std::string& approval_id);
    void mark_panel(const std::string& panel_id, const std::string& title, float x, float y, float w, float h, float strip);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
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
    WidgetRect warnings;      // empty when none or no room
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
ApprovalLayoutInput approval_layout_input(const ApprovalList& cards, float width, float window_h);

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

}  // namespace caliper_host
