#pragma once
// The event ring (design/instruments.md, Events): the last changes of each kind that
// happened in the app, which the command events.wait gives to an agent.
//
// registry/events.toml defines the kinds and public fields. Each push adds
// one to the sequence. Zero marks the cursor before the first event.
// A snapshot includes pending approvals, app state and every job in the
// tray, even after the ring drops the corresponding changes.
//
// A cursor is the seq of the last event a reader looked at; 0 reads from the
// oldest event kept. It counts the events of one ring, thus a client of
// events.wait gives the session() of that ring back with its cursor. A read
// returns the events after the cursor that match a filter of kinds and
// panels, at most `limit`, and a new cursor past every event it looked at.
// When the ring dropped events after the cursor before the read, `lost` spans
// the gap through the last eviction of a requested kind.
//
// Threads: push(), read(), wait() and close() are safe from any thread. The
// handler of events.wait never waits, because the command queue runs it on
// the frame thread; wait_for_events() holds a caller's own thread instead (the
// thread of a Caliper API request), then reads through the queue again.
// Nothing here throws.
//
// The ring, the handler and the feeds are in src/core/session/event_ring.cpp.
// The blueprint runtime and its controls push picks, selections, control changes and
// run changes through EventSink, which event.h declares with the event itself.
#include "protocol/caliper_codes.gen.h"
#include "core/jobs/job_events.h"
#include <atomic>

#include <core/session/event.h>   // EventKind, Event, EventSink

#include <core/commands/journal.h>
#include <core/commands/queue.h>
#include <core/commands/registry.h>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_builder {

// Which events a reader wants. An empty list means every one; a panel filter
// never matches an event without a panel.
struct EventFilter {
    std::vector<EventKind> kinds;
    std::vector<std::string> panels;
    std::uint64_t job = 0;  // Zero is outside the ID space and selects all jobs.
    bool viewer = false;   // A link can follow only its viewer commands.
};

struct EventRead {
    std::vector<Event> events;        // oldest first
    std::uint64_t cursor = 0;         // past every event looked at
    std::uint64_t lost = 0;           // span through the latest relevant eviction
    bool more = false;                // more matching events wait beyond the limit
    bool ended = false;               // nothing after the cursor matches, and no event can follow
};

class EventRing : public EventSink, public JobEventSink, public std::enable_shared_from_this<EventRing> {
public:
    static constexpr std::size_t kCapacity = 1024;

    explicit EventRing(std::size_t capacity = kCapacity);
    ~EventRing() override;
    EventRing(const EventRing&) = delete;
    EventRing& operator=(const EventRing&) = delete;

    // The public identity of this workspace session, stable for the life of the ring.
    const std::string& session() const;
    std::uint64_t push(Event event) override;
    std::unique_ptr<JobPublication> track_job() override;
    // Publish after the command drain and all deferred actions for this frame.
    void publish_frame(const AppEvent& app);
    // The pending command owns its record until the decision or withdrawal.
    ApprovalRecord request_approval(ApprovalEvent request, CommandOrigin origin);
    // State and cursor share one lock. Reads after this cursor cannot miss
    // an update that arrived while the client received its snapshot. The
    // session end is no state, thus the cursor stays before that event.
    EventRead snapshot(const EventFilter& filter = {}) const;
    // Only the fields the local tray reads. A job result stays with its event.
    std::shared_ptr<const std::vector<JobEvent>> job_snapshot() const;

    // The events after `cursor` that match, at most `limit`.
    EventRead read(std::uint64_t cursor, const EventFilter& filter, std::size_t limit) const;
    // Blocks until an event after `cursor` matches, the deadline passes or
    // close() is called; true when one matches.
    bool wait(std::uint64_t cursor, const EventFilter& filter, std::optional<std::chrono::steady_clock::time_point> deadline = {}) const;
    // As wait(), but when `max_waiting` callers are held already and no event
    // matches, it returns empty at once and holds nothing.
    std::optional<bool> wait_if_room(std::uint64_t cursor, const EventFilter& filter,
                                     std::optional<std::chrono::steady_clock::time_point> deadline,
                                     std::size_t max_waiting, const std::atomic<bool>* cancelled = nullptr) const;
    // A disconnected caller no longer owns a wait slot.
    void cancel_wait(std::atomic<bool>& cancelled);
    // The ring owns the worker even if the client drops the result.
    std::future<std::string> read_async(CommandQueue& queue, CommandInvocation invocation,
                                          std::shared_ptr<std::atomic<bool>> cancelled);
    // The seq of the newest event; 0 before the first.
    std::uint64_t latest() const;
    // The callers that wait() holds now, such as a long poll of events.wait;
    // with a kind, only those whose filter takes that kind.
    std::size_t waiting(std::optional<EventKind> kind = std::nullopt) const;
    // Waits until each caller of a session that stated its end has left. A
    // borrowed ring stays with its owner.
    void end_session();
    // Wakes every waiter; later pushes are dropped.
    void close();

private:
    friend class CommandJobs;
    std::size_t capacity() const;
    class JobRecord;
    class CardRecord;
    std::uint64_t publish(Event event, Event* record, bool remove = false);
    struct State;
    std::unique_ptr<State> state_;
};

// A follow waits for a future event or a disconnect.
bool is_event_follow(const nlohmann::json& args);

// The handler of events.wait: reads the ring at once, never waits.
CommandOutput events_wait_command(const CommandContext& context, EventRing& ring);

// The one event that states the end of a session to the readers of its ring.
Event session_end_event(const End& end);

// Each held call takes one command slot until it returns or disconnects.
// Eight waits leave 24 of the 32 default Caliper API slots for commands
// that can produce the events (ApiOptions::max_commands).
inline constexpr std::size_t kMaxEventWaits = 8;
inline constexpr const char* kEventsTooManyWaits = caliper_codes::kEventsTooManyWaits;

// Caliper API submits events.wait to the queue. A snapshot returns at once.
// A cursor of another session is refused, and the error names this session.
// After an empty read the caller waits on the ring, then submits a read at
// the returned cursor. A follow request has no deadline because the job
// duration is unknown. Other requests use timeout_s.
//
// The close of a session refuses each command, but the stream has its own
// end, the session event. The ring thus answers the reads from the start of
// the close until the owner releases the session. A read whose filter takes
// that event answers when it is in the ring, with each event before it and no
// limit, or at its timeout_s. Another read answers command.shutdown when no
// later event can match.
CommandResult wait_for_events(CommandQueue& queue, EventRing& ring, CommandInvocation invocation,
                              const std::atomic<bool>* cancelled = nullptr);

// Holds EventRing::close(), and thus Session::close(), until it goes, as a
// caller inside wait_for_events() does. A caller that hands events.wait to a
// thread of its own takes one before the thread starts and lets it go after
// wait_for_events() returns, so that the session cannot close between the
// two. Take it only while the ring is open.
class EventWaitHold {
public:
    explicit EventWaitHold(const EventRing& ring);
    ~EventWaitHold();
    EventWaitHold(const EventWaitHold&) = delete;
    EventWaitHold& operator=(const EventWaitHold&) = delete;

private:
    const EventRing* ring_;
};

// The feed from the journal: a do, undo or redo of a command that edits the
// open blueprint becomes a blueprint event, and a decided approval an approval event.
// The session calls it from the journal's on_append, on the appending thread,
// with the instrument id of the blueprint open after the command ("" for none), which a
// blueprint event carries as `instrument`.
void note_journal_event(EventSink& sink, const JournalEvent& event, const std::string& instrument = {});

}  // namespace caliper_builder
