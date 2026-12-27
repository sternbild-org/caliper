// The strip shows errors from the last validation and retains text while an edit waits.
#include "app/builder/builder_draft.h"

#include "runtime/interface_engine/luau_checks.h"

#include <utility>

namespace caliper_host {

void BuilderDraft::start(bool editing, std::string text) {
    editing_ = editing;
    draft_pending_ = false;
    refresh(std::move(text));
}

void BuilderDraft::set_text(std::string text) {
    draft_ = std::move(text);
}

void BuilderDraft::refresh(std::string text) {
    set_text(std::move(text));
    diagnostics_.clear();
}

caliper_builder::BlueprintTextCheck BuilderDraft::validate(const caliper_builder::blueprint::SourceResolver& resolver) {
    auto check = caliper_builder::check_blueprint_text(caliper_ui::luau_checks(), draft_, resolver);
    diagnostics_.clear();
    if (check.error) {
        for (const auto& d : check.diagnostics)
            if (d.is_error()) diagnostics_.push_back(d);
        if (diagnostics_.empty()) {
            caliper_builder::blueprint::Diagnostic d;
            d.code = check.error.code;
            d.message = check.error.message;
            diagnostics_.push_back(d);
        }
        draft_pending_ = true;
    } else {
        draft_pending_ = false;
    }
    return check;
}

}  // namespace caliper_host
