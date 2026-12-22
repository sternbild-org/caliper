#pragma once
// One event of the event ring and the sink that producers push it to (events.h has the
// ring, design/instruments.md, Events). The kinds and their fields are described at the top
// of events.h. A producer, such as the blueprint runtime, includes this header alone, so
// that it needs neither the ring nor the command queue. event.cpp defines the functions.
#include "core/events_gen.h"
#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <memory>
#include <string>
#include <string_view>

namespace caliper_builder {

const char* event_kind_name(EventKind kind);
std::optional<EventKind> event_kind_from_name(std::string_view name);

struct CommandResult;
struct CommandInvocation;
struct CommandOwner;

// One event. seq and time are set by the ring on push.
struct Event {
    std::uint64_t seq = 0;
    std::string time;                 // UTC ISO 8601 with milliseconds
    EventKind kind = EventKind::pick;
    std::string panel;                // the blueprint panel or control; empty: none
    std::string view;                 // pick and select: the live view; empty: none
    std::string origin = "ui";        // "ui", "builder", "agent", "mcp", "api" or "script"
    nlohmann::json fields = nlohmann::json::object();   // the kind's own fields (design/instruments.md)
    // Tray snapshots copy the event header each frame. A query page can be
    // large, so all readers share the immutable end until they need JSON.
    std::shared_ptr<const CommandResult> end;
    // The party that submitted the command of a command job (CommandOwner).
    // Null for an event that holds no answer of a command.
    std::shared_ptr<const CommandOwner> owner;
    // The card belongs to both windows of the person. Other readers get only the event.
    std::shared_ptr<const nlohmann::json> card;
};

// The event in the command table's form: seq, time, kind, panel, view and
// origin (null for an empty panel or view), then the kind's fields. An event
// with an owner gives the answer of its command, `result` or `code`, `reason`
// and `where`, only to a reader that the owner allows. Every other reader,
// and a call without a reader, gets the event without the answer, and its
// `label` is the name of the command without an argument.
nlohmann::json event_json(const Event& event, const CommandInvocation* reader = nullptr);

// Where producers push events: the session's ring, or a test's recorder.
class EventSink {
public:
    virtual ~EventSink() = default;
    // Records the event and returns its seq; 0 when the sink is closed.
    virtual std::uint64_t push(Event event) = 0;
};

}  // namespace caliper_builder
