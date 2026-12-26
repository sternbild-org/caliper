#pragma once
// page_approval_cards.h: the approval cards of a browser page. The snapshot of the session gives the cards of the runs
// that the browser session of the page asked for (caliper_builder::PageApprovals), and approval.decide takes the
// decision of the person. The strip of the app window draws them (approval_strip.h), and the outcome of a card is the
// outcome that the app window shows.
#include "runtime/blueprint_runtime/approval_strip.h"

#include <core/session/page_snapshot.h>

#include <string>
#include <utility>
#include <vector>

namespace caliper_host {

class PageApprovalCards final : public ApprovalCardList {
public:
    struct Decision {
        std::string id;
        bool approve = false;
    };

    // Takes the cards of a snapshot.
    void read(const caliper_builder::PageApprovals& approvals, double now);
    void frame(double now) { drop_decided(now); }

    bool approve(const std::string& id) override { return decide(id, true); }
    bool deny(const std::string& id) override { return decide(id, false); }
    // A rule for later runs is a setting of the app window.
    bool allow_always(const std::string&, bool) override { return false; }

    // The decisions since the last call, for the page to send.
    std::vector<Decision> take_decisions() { return std::exchange(decisions_, {}); }
    // The app refused the decision, or it did not reach the app.
    void refuse_decision(const std::string& id, const caliper_builder::Error& error);
    // The app refused the start of `script` before it made a card, thus no snapshot tells the reason.
    void refuse_start(const std::string& script, const caliper_builder::Error& error, double now);

private:
    bool decide(const std::string& id, bool approve);

    std::vector<Decision> decisions_;
};

}  // namespace caliper_host
