// The names of the event kinds and the event in the command table's form (event.h,
// design/instruments.md, Events). The ring itself is in event_ring.cpp.
#include <core/session/event.h>
#include "core/events_gen.h"

#include "core/events_json.gen.h"
#include "core/commands/command.h"
#include <iterator>
#include <string_view>

namespace caliper_builder {

using json = nlohmann::json;

const char* event_kind_name(EventKind kind) {
    return kEventKinds[static_cast<unsigned>(kind)];
}

std::optional<EventKind> event_kind_from_name(std::string_view name) {
    for (std::size_t i = 0; i < std::size(kEventKinds); ++i)
        if (name == kEventKinds[i]) return static_cast<EventKind>(i);
    return std::nullopt;
}

namespace {

// The answer of a command at the end of its job: the result of a success,
// or the error of a failure. An error can quote the data of the query or the
// file that failed, thus it belongs to the owner as the result does.
bool answer_key(std::string_view key) {
    return key == "result" || key == "code" || key == "reason" || key == "where";
}

}  // namespace

nlohmann::json event_json(const Event& event) { return event_reply(event, nullptr).header; }

EventReply event_reply(const Event& event, const CommandInvocation* reader) {
    const bool answered = event.owner && reader && event.owner->allows(*reader);
    json out = json::object();
    if (event.fields.is_object())
        for (const char* key : event_keys(event.kind)) {
            if (event.owner && !answered && answer_key(key)) continue;
            const auto it = event.fields.find(key);
            if (it != event.fields.end()) out[key] = *it;
        }
    // The label names an argument of the command, such as the ID of an
    // instrument, thus every other reader gets the name of the command alone.
    if (event.owner && !answered && out.contains("label")) out["label"] = event.fields.at("command");
    // A cleared selection names no entity.
    if (event.kind == EventKind::select && !out.contains(event_field::kEntities)) out[event_field::kEntities] = json::array();
    out[event_field::kSeq] = event.seq;
    out[event_field::kTime] = event.time;
    out[event_field::kKind] = event_kind_name(event.kind);
    out[event_field::kPanel] = event.panel.empty() ? json(nullptr) : json(event.panel);
    out[event_field::kView] = event.view.empty() ? json(nullptr) : json(event.view);
    out[event_field::kOrigin] = event.origin;
    return {std::move(out), answered && event.end && event.end->ok ? event.end : nullptr};
}

}  // namespace caliper_builder
