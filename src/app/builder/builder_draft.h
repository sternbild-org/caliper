// BuilderDraft keeps the editable blueprint text and its diagnostics on the frame thread.
// The pane submits validated text and the strip consumes the requested line.
#pragma once

#include "core/session/blueprint_edit.h"

#include <string>
#include <vector>

namespace caliper_host {

class BuilderDraft {
public:
    bool editing() const { return editing_; }
    bool pending() const { return editing_ && draft_pending_; }
    const std::string& text() const { return draft_; }
    const std::vector<caliper_builder::blueprint::Diagnostic>& diagnostics() const { return diagnostics_; }
    int follow_line() const { return text_follow_; }

    void start(bool editing, std::string text);
    void set_text(std::string text);
    void refresh(std::string text);
    void defer() { draft_pending_ = true; }
    caliper_builder::BlueprintTextCheck validate(const caliper_builder::blueprint::SourceResolver& resolver);
    void follow(int line) { text_follow_ = line; }

private:
    bool editing_ = false;
    int text_follow_ = -1;   // text_follow_line()
    std::string draft_;
    bool draft_pending_ = false;
    std::vector<caliper_builder::blueprint::Diagnostic> diagnostics_;
};

}  // namespace caliper_host
