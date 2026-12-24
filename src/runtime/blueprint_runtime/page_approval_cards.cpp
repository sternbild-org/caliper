// page_approval_cards.cpp: the approval cards of a browser page (page_approval_cards.h).
#include "runtime/blueprint_runtime/page_approval_cards.h"

#include <core/names_gen.h>

namespace caliper_host {

namespace cb = caliper_builder;

void PageApprovalCards::read(const cb::PageApprovals& page, double now) {
    Approvals approvals;
    for (const auto& card : page.waiting) approvals.waiting.push_back(card.id);
    approvals.card = [&](std::size_t i) {
        const auto& from = page.waiting[i];
        ApprovalCard card;
        static_cast<cb::ApprovalCardText&>(card) = from.text;
        card.id = from.id;
        card.name = from.command;
        card.origin = cb::command_origin_name(cb::CommandOrigin::ui);
        return card;
    };
    approvals.outcome = [&](const std::string& id) -> std::optional<cb::CommandResult> {
        const auto it = page.decided.find(id);
        if (it == page.decided.end()) return std::nullopt;
        return it->second;
    };
    update(approvals, now);
}

bool PageApprovalCards::decide(const std::string& id, bool approve) {
    for (ApprovalCard& card : cards_) {
        if (card.id != id || card.state != ApprovalState::waiting) continue;
        card.state = ApprovalState::deciding;
        decisions_.push_back({id, approve});
        return true;
    }
    return false;
}

void PageApprovalCards::refuse_decision(const std::string& id, const cb::Error& error) {
    decision_refused(id, error.code.empty() ? error.message : error.code + ": " + error.message);
}

void PageApprovalCards::refuse_start(const std::string& script, const cb::Error& error, double now) {
    ApprovalCard card;
    card.name = "run.start";
    card.id = card.name;
    card.who = caliper_names::kProductWebTitle;
    card.what = card.name + " \xC2\xB7 " + script;   // · as approval_what() has it
    settle(card, cb::CommandResult::failure("", error), now);
    add(std::move(card));
}

}  // namespace caliper_host
