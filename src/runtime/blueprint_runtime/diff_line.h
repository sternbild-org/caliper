#pragma once
// diff_line.h: one line of the compact diff of a change to a blueprint, as data. The builder makes
// the lines (diff_card.h), the side chat's conversation keeps them (app/chat/chat_conversation.h),
// and the cards draw them (diff_card.h, approval_strip.h).
#include <string>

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

}  // namespace caliper_host
