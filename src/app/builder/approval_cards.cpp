// The app reads pending cards from the session and sends decisions to the queue.
// Both windows use the layout and draw code in approval_strip.cpp.
#include "app/builder/approval_cards.h"

#include <iostream>

#if CALIPER_WITH_BUILDER
#include "protocol/caliper_codes.gen.h"
#include "core/names_gen.h"
#include <core/commands/permissions.h>
#include <core/commands/queue.h>
#include <core/commands/registry.h>
#include <core/session/run_control.h>
#include <core/session/session.h>
#include <core/session/events.h>
#include <chrono>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#if !defined(__EMSCRIPTEN__)
#include <filesystem>
#include <fstream>
#endif
#include <set>
#include <string>
#include "app/shell/stderr_line.h"
#include <sstream>
#endif

namespace caliper_host {

#if CALIPER_WITH_BUILDER

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using nlohmann::json;

namespace {
// A log line goes to the test's stream when there is one, and otherwise to standard error as one whole line.
void approval_line(std::ostream* err, const std::string& text) {
    if (err) *err << text << std::endl;
    else write_stderr_line(text);
}

}  // namespace

// ---- the logic ----------------------------------------------------------------------------

ApprovalCards::ApprovalCards() = default;

ApprovalCards::ApprovalCards(Hooks hooks) : hooks_(std::move(hooks)) {}

void ApprovalCards::set_decisions(const std::string& path) {
    decisions_path_ = path;
    decisions_read_ = 0;
    decisions_waiting_.clear();
}

void ApprovalCards::clear() {
    cards_.clear();
    decisions_made_.clear();
    session_ = nullptr;
    owned_.reset();
    source_ = nullptr;
}

void ApprovalCards::line(const ApprovalCard& c, const std::string& detail) {
    if (hooks_.log) hooks_.log(c.origin + " approval", c.what, detail);
    std::ostringstream o;
    o << "[approval] " << c.id << " " << c.name << " (" << c.origin << ") " << detail;
    approval_line(hooks_.err, o.str());
}

void ApprovalCards::sync(cb::Session* s, bool busy, double now) {
    if (s != session_) {
        session_ = s;
        owned_ = s ? std::make_unique<SessionApprovals>(*s) : nullptr;
    }
    sync_source(owned_.get(), busy, now);
}

void ApprovalCards::sync_source(ApprovalSource* s, bool busy, double now) {
    if (s != source_) {
        cards_.clear();
        decisions_made_.clear();
        source_ = s;
    }
    if (!s) return;
    if (!busy && s->changed()) read_pending(*s, now);
    apply_decisions();
    cards_.erase(std::remove_if(cards_.begin(), cards_.end(),
                                [&](const ApprovalCard& c) {
                                    return c.state != ApprovalState::waiting && c.state != ApprovalState::deciding &&
                                           now - c.decided_at >= kKeepDecided;
                                }),
                 cards_.end());
}

void ApprovalCards::read_pending(ApprovalSource& s, double now) {
    const std::vector<cb::PendingApproval> pending = s.pending();
    std::set<std::string> ids;
    bool changed = false;
    for (const cb::PendingApproval& p : pending) {
        ids.insert(p.approval);
        if (find(p.approval)) continue;
        cards_.push_back(s.card(p));
        line(cards_.back(), "waiting");
        changed = true;
    }
    for (ApprovalCard& c : cards_) {
        if ((c.state == ApprovalState::waiting || c.state == ApprovalState::deciding) && !ids.count(c.id)) {
            settle(s, c, now);
            changed = true;
        }
    }
    // The waiting cards first, oldest first, then the decided ones.
    if (changed)
        std::stable_partition(cards_.begin(), cards_.end(), [](const ApprovalCard& c) {
            return c.state == ApprovalState::waiting || c.state == ApprovalState::deciding;
        });
}

ApprovalCard SessionApprovals::card(const cb::PendingApproval& p) {
    ApprovalCard c;
    c.id = p.approval;
    c.invocation = p.invocation;
    if (p.card) p.card->get_to(static_cast<ApprovalCardContent&>(c));
    return c;
}

std::vector<cb::PendingApproval> SessionApprovals::pending() { return session_.registry().pending_approvals(); }

bool SessionApprovals::changed() {
    auto& events = session_.events();
    const cb::EventFilter approvals{{cb::EventKind::approval}, {}};
    if (!cursor_) {
        cursor_ = events.snapshot(approvals).cursor;
        return true;
    }
    const auto latest = events.latest();
    if (*cursor_ == latest) return false;
    // One change is enough to refresh all private reviews from their owner.
    // Keep the earlier cursor if another request arrives during that read.
    const auto changes = events.read(*cursor_, approvals, 1);
    cursor_ = latest;
    return changes.lost || !changes.events.empty();
}

std::optional<cb::CommandResult> SessionApprovals::outcome(const std::string& id) {
    return session_.queue().approval_outcome(id);
}

std::future<cb::CommandResult> SessionApprovals::decide(const std::string& id, bool approve) {
    cb::CommandQueue& q = session_.queue();
    return approve ? q.approve(id) : q.deny(id);
}

cb::Error SessionApprovals::allow_always(const cb::CommandInvocation& parked, bool saved) {
    return session_.allow_always(parked, saved ? cb::RuleScope::saved : cb::RuleScope::session);
}

void ApprovalCards::settle(ApprovalSource& s, ApprovalCard& c, double now) {
    std::optional<cb::CommandResult> r;
    if (const auto it = decisions_made_.find(c.id); it != decisions_made_.end()) {
        if (it->second.valid() && it->second.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            r = it->second.get();
            if (r->error.code == caliper_codes::kCommandUnknownApproval) r.reset();
        }
        decisions_made_.erase(it);
    }
    if (!r) r = s.outcome(c.id);
    std::string detail;
    if (r && r->error.code == caliper_codes::kCommandNeedsApproval && !r->approval.empty() && r->approval != c.id) {
        // What the card showed changed while it waited, so the approval is
        // void and the command waits again on a new card, for the new
        // content, which the pending approvals already list: this card goes
        // at once, as no outcome.
        c.state = ApprovalState::withdrawn;
        c.decided_at = now - kKeepDecided;
        line(c, "reissued as " + r->approval);
        return;
    }
    if (!r) {
        c.state = ApprovalState::withdrawn;
        detail = "withdrawn";
    } else if (r->ok) {
        c.state = ApprovalState::approved;
        detail = "approved";
    } else if (r->error.code == caliper_codes::kCommandDenied) {
        c.state = ApprovalState::denied;
        detail = "denied";
    } else if (r->error.code == caliper_codes::kCommandCancelled || r->error.code == caliper_codes::kCommandShutdown) {
        c.state = ApprovalState::withdrawn;
        detail = "cancelled";
    } else {
        // Approved, and then the command failed, such as an edit whose change
        // is no longer the one shown.
        c.state = r->error.code == caliper_codes::kHistoryConflict ? ApprovalState::conflict : ApprovalState::failed;
        c.error = r->error.code;
        detail = r->error.code;
    }
    c.decided_at = now;
    line(c, detail);
}

bool ApprovalCards::decide(const std::string& id, bool approve) {
    if (!source_) return false;
    for (ApprovalCard& c : cards_) {
        if (c.id != id || c.state != ApprovalState::waiting) continue;
        decisions_made_[id] = source_->decide(id, approve);
        c.state = ApprovalState::deciding;
        return true;
    }
    return false;
}

bool ApprovalCards::decide_rule(const std::string& id, bool saved) {
    if (!source_) return false;
    for (ApprovalCard& c : cards_) {
        if (c.id != id || c.state != ApprovalState::waiting || !c.rules) continue;
        const cb::Error e = source_->allow_always(c.invocation, saved);
        if (e) {
            std::ostringstream o;
            o << "[approval] " << c.name << ": no rule added: " << e.code;
            approval_line(hooks_.err, o.str());
            // The card still waits for the person, thus it states why the click had no effect.
            const std::string why = e.code + ": " + e.message;
            if (std::find(c.warnings.begin(), c.warnings.end(), why) == c.warnings.end()) c.warnings.push_back(why);
            return false;
        }
        if (hooks_.log)
            hooks_.log(saved ? "rule saved" : "rule for this session", c.name, c.origin == "mcp" ? "mcp" : "side chat");
        std::ostringstream o;
        o << "[approval] " << c.id << " " << c.name << " (" << c.origin << ") "
          << (saved ? "rule saved" : "rule for this session");
        approval_line(hooks_.err, o.str());
        return decide(id, true);
    }
    return false;
}

bool ApprovalCards::allow_always(const std::string& id, bool saved) { return decide_rule(id, saved); }

bool ApprovalCards::approve(const std::string& id) { return decide(id, true); }

bool ApprovalCards::deny(const std::string& id) { return decide(id, false); }

void ApprovalCards::apply_decisions() {
    if (decisions_path_.empty()) return;
#if !defined(__EMSCRIPTEN__)   // the test-only decisions file; a browser has no files
    if (waiting()) {
        std::error_code ec;
        const std::uintmax_t size = std::filesystem::file_size(decisions_path_, ec);
        if (!ec && size > decisions_read_) {
            std::ifstream in(decisions_path_, std::ios::binary);
            in.seekg((std::streamoff)decisions_read_);
            std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            // Whole lines only; a line still being written waits.
            const size_t last = text.rfind('\n');
            if (last != std::string::npos) {
                decisions_read_ += last + 1;
                size_t start = 0;
                while (start <= last) {
                    const size_t end = text.find('\n', start);
                    std::string l = text.substr(start, end - start);
                    start = end + 1;
                    while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
                    if (!l.empty() && l[0] != '#') decisions_waiting_.push_back(l);
                }
            }
        }
    }
#endif
    // Each decision goes to the oldest waiting card that matches; one that
    // finds none waits for a card.
    for (auto it = decisions_waiting_.begin(); it != decisions_waiting_.end();) {
        char verb[16] = "", name[72] = "", origin[16] = "";
        const int got = std::sscanf(it->c_str(), "%15s %71s %15s", verb, name, origin);
        const std::string v = verb;
        if (got < 2 || (v != "approve" && v != "deny" && v != "session" && v != "always")) {
            std::ostringstream o;
            o << "[approval] decision line ignored: " << *it;
            approval_line(hooks_.err, o.str());
            it = decisions_waiting_.erase(it);
            continue;
        }
        std::string id;
        bool rules = false;
        for (const ApprovalCard& c : cards_)
            if (c.state == ApprovalState::waiting && c.name == name && (got < 3 || c.origin == origin)) {
                id = c.id;
                rules = c.rules;
                break;
            }
        if (id.empty()) {
            ++it;
            continue;
        }
        it = decisions_waiting_.erase(it);
        if (v == "session" || v == "always") {
            if (!rules) {
                std::ostringstream o;
                o << "[approval] decision line ignored, the card offers no rule: " << v << " " << name;
                approval_line(hooks_.err, o.str());
                continue;
            }
            decide_rule(id, v == "always");
        } else {
            decide(id, v == "approve");
        }
    }
}

struct ApprovalTray::Impl {
    Hooks hooks;
    ApprovalCards cards;
    ApprovalStrip strip{cards};
    bool started = false;
    bool closed = false;
};

ApprovalTray::ApprovalTray() : impl_(std::make_unique<Impl>()) {}

ApprovalTray::~ApprovalTray() = default;

void ApprovalTray::start(Hooks hooks) {
    Impl& im = *impl_;
    im.hooks = std::move(hooks);
    ApprovalCards::Hooks ch;
    ch.log = im.hooks.log;
    ch.err = im.hooks.err;
    im.cards = ApprovalCards(ch);
    im.cards.set_decisions(im.hooks.decisions);
    im.started = true;
}

void ApprovalTray::frame(caliper_builder::Session* session, bool busy, double now) {
    Impl& im = *impl_;
    if (!im.started || im.closed) return;
    im.cards.sync(session, busy, now);
    im.strip.frame(now);
}

void ApprovalTray::close() {
    impl_->closed = true;
    impl_->cards.clear();
}

void ApprovalTray::draw_strip() {
    if (impl_->started && !impl_->closed) impl_->strip.draw_strip();
}

int ApprovalTray::shown_waiting() const { return impl_->strip.shown_waiting(); }

void ApprovalTray::point_to(const std::string& approval_id) { impl_->strip.point_to(approval_id); }

void ApprovalTray::mark_panel(const std::string& panel_id, const std::string& title, float x, float y, float w,
                              float h, float strip) {
    if (impl_->started && !impl_->closed) impl_->strip.mark_panel(panel_id, title, x, y, w, h, strip);
}

#else  // !CALIPER_WITH_BUILDER

// Without the builder there are no approvals to show.
struct ApprovalTray::Impl {};

ApprovalTray::ApprovalTray() : impl_(std::make_unique<Impl>()) {}
ApprovalTray::~ApprovalTray() = default;
void ApprovalTray::start(Hooks) {}
void ApprovalTray::frame(caliper_builder::Session*, bool, double) {}
void ApprovalTray::draw_strip() {}
void ApprovalTray::mark_panel(const std::string&, const std::string&, float, float, float, float, float) {}
void ApprovalTray::point_to(const std::string&) {}
void ApprovalTray::close() {}
int ApprovalTray::shown_waiting() const { return 0; }

#endif

}  // namespace caliper_host
