// The event ring (events.h, design/instruments.md, Events).
//
// The ring keeps a history per kind in one sequence under one mutex. A
// condition variable wakes the readers that wait in wait(). A command
// checks the session before it uses the cursor as a position in this ring.
//
// wait_for_events() counts its callers by ring, and close() returns only
// after every caller of its ring has left, so that no caller touches the
// queue or the ring after the session that owns them goes away. The owner
// shuts its queue down before it closes the ring (Session::close()), thus a
// caller that close() wakes gets its last answer from the queue at once.
//
// The session event seals the ring under the same lock. The seal is the one
// release of the readers at the close of a session, thus a reader that leaves
// its wait for the close finds the end in the ring.
#include <core/session/events.h>
#include <core/command_keys.gen.h>
#include "core/events_gen.h"
#include "core/events_json.gen.h"
#include "core/jobs/background_tasks.h"
#include "protocol/platform/random.h"

#include <core/commands/command_table.h>
#include <core/commands/schema.h>
#include <core/session/blueprint_edit.h>

#include <algorithm>
#include <condition_variable>
#include <set>
#include <map>
#include <mutex>
#include <utility>

namespace caliper_builder {

namespace {

using json = nlohmann::json;

constexpr double kDefaultTimeoutS = 10.0;
constexpr double kMaxTimeoutS = 60.0;
constexpr std::size_t kDefaultLimit = 64;
constexpr std::size_t kMaxLimit = 256;

bool matches(const Event& e, const EventFilter& f) {
    if (f.job && (e.kind != EventKind::job || e.fields.value("job", std::uint64_t{}) != f.job)) return false;
    if (f.viewer && (e.origin != "viewer" || e.fields.value("command", "") != "instrument.list")) return false;
    if (!f.kinds.empty() && std::find(f.kinds.begin(), f.kinds.end(), e.kind) == f.kinds.end()) return false;
    if (!f.panels.empty() &&
        (e.panel.empty() || std::find(f.panels.begin(), f.panels.end(), e.panel) == f.panels.end()))
        return false;
    return true;
}

// The arguments of events.wait, which the registry checked against the schema.
struct WaitArgs {
    std::uint64_t cursor = 0;
    EventFilter filter;
    bool snapshot = false;  // Preserve cursor replay unless the reader requests current state.
    bool follow = false;    // Older clients use the bounded long poll.
    double timeout_s = kDefaultTimeoutS;
    std::size_t limit = kDefaultLimit;
};

WaitArgs wait_args(const json& args, bool viewer = false) {
    WaitArgs w;
    if (!args.is_object()) return w;
    w.filter.viewer = viewer;
    if (args.contains("job") && args["job"].is_number_integer()) w.filter.job = args["job"].get<std::uint64_t>();
    w.snapshot = args.contains("snapshot") && args["snapshot"] == true;
    w.follow = args.contains("follow") && args["follow"] == true;
    const auto cursor = args.find("cursor");
    if (cursor != args.end() && cursor->is_number_unsigned())
        w.cursor = cursor->get<std::uint64_t>();
    else if (cursor != args.end() && cursor->is_number_integer() && cursor->get<std::int64_t>() > 0)
        w.cursor = static_cast<std::uint64_t>(cursor->get<std::int64_t>());
    const auto kinds = args.find("kinds");
    if (kinds != args.end() && kinds->is_array())
        for (const json& k : *kinds)
            if (k.is_string())
                if (auto kind = event_kind_from_name(k.get<std::string>())) w.filter.kinds.push_back(*kind);
    const auto panels = args.find("panels");
    if (panels != args.end() && panels->is_array())
        for (const json& p : *panels)
            if (p.is_string()) w.filter.panels.push_back(p.get<std::string>());
    const auto timeout = args.find("timeout_s");
    if (timeout != args.end() && timeout->is_number())
        w.timeout_s = std::clamp(timeout->get<double>(), 0.0, kMaxTimeoutS);
    const auto limit = args.find("limit");
    if (limit != args.end() && limit->is_number_integer())
        w.limit = static_cast<std::size_t>(std::clamp<std::int64_t>(limit->get<std::int64_t>(), 1, kMaxLimit));
    return w;
}

// A target of a blueprint event: the panel or the control the command names.
std::string blueprint_event_panel(const JournalEvent& e) {
    const bool names_one = e.name == "panel.create" || e.name == "panel.patch" || e.name == "panel.remove" ||
                           e.name == "control.create" || e.name == "control.patch" || e.name == "control.remove";
    if (!names_one || !e.args.is_object()) return {};
    const auto id = e.args.find("id");
    return id != e.args.end() && id->is_string() ? id->get<std::string>() : std::string();
}

// Whether a journaled do event changed the open blueprint: a blueprint edit, a piece
// command that moves pins, or a command that opens another blueprint. The session keeps
// back a piece.update that moved none. A dry run is never journaled; an edit of a
// stacked preview is not journaled either.
bool changes_open_blueprint(const std::string& name) {
    return is_blueprint_edit_command(name) || name == "piece.save" || name == "piece.update" ||
           name == "blueprint.new" || name == "blueprint.open" || name == "instrument.open";
}

// Event numbers repeat across processes. Use the 16-byte size of a UUID
// (RFC 9562) and a random hexadecimal ID as in Redis replication.
std::string event_session_id() {
    std::uint8_t bytes[16];
    caliper::platform::secure_random(bytes, sizeof bytes);
    constexpr char hex[] = "0123456789abcdef";
    std::string id;
    id.reserve(2 * sizeof bytes);
    for (const auto byte : bytes) {
        id += hex[byte >> 4];
        id += hex[byte & 0xf];
    }
    return id;
}

// The callers inside wait_for_events(), by ring. It is never destroyed, so
// that a ring destroyed at exit can still look at it.
struct Callers {
    std::mutex mutex;
    std::condition_variable left;
    std::map<const EventRing*, std::size_t> count;
};

Callers& callers() {
    static Callers* const c = new Callers;
    return *c;
}

}  // namespace

struct EventRing::State {
    const std::string session = event_session_id();
    std::size_t capacity = kCapacity;
    mutable std::mutex mutex;
    mutable std::condition_variable changed;
    // One ordered history and separate eviction queues. A busy producer
    // must never consume the space that preserves another kind of event.
    std::map<std::uint64_t, Event> events;
    std::map<EventKind, std::set<std::uint64_t>> retained;
    std::map<EventKind, std::uint64_t> evicted;
    Event frame;
    // Each owner lends its record until it publishes the removal. The ring
    // holds no second list of job values to reconcile after a clear.
    std::set<const Event*> records;
    std::shared_ptr<const std::vector<JobEvent>> tray;
    std::uint64_t next = 1;      // the seq of the next push
    std::uint64_t end = 0;       // the seq of the session event, the last one; 0 before it
    bool closed = false;
    caliper::BackgroundTasks readers;
    std::vector<const EventFilter*> waiting;   // the filters of the callers blocked in wait()

    // The cursor a read starts after: a cursor beyond the newest event reads
    // from the oldest event kept. The command checks the session first.
    std::uint64_t start(std::uint64_t cursor) const { return cursor >= next ? 0 : cursor; }
    std::uint64_t gap(const EventFilter& filter) const {
        std::uint64_t last = 0;
        for (const auto& [kind, seq] : evicted) {
            // No other kind can match a job ID, even without a kinds filter.
            if (filter.job && kind != EventKind::job) continue;
            if (filter.kinds.empty() || std::find(filter.kinds.begin(), filter.kinds.end(), kind) != filter.kinds.end())
                last = std::max(last, seq);
        }
        return last;
    }
};

EventRing::EventRing(std::size_t capacity) : state_(std::make_unique<State>()) {
    state_->capacity = std::max<std::size_t>(1, capacity);
}

std::size_t EventRing::capacity() const { return state_->capacity; }

const std::string& EventRing::session() const { return state_->session; }

EventRing::~EventRing() { close(); }

// The job owns this record. Destruction covers clear, eviction and
// teardown alike. A detached worker cannot prolong the workspace lifetime.
class EventRing::JobRecord final : public JobPublication {
public:
    explicit JobRecord(std::weak_ptr<EventRing> ring) : ring_(std::move(ring)) {}

    void report(const JobEvent& job) override {
        if (auto ring = ring_.lock()) {
            Event event;
            event.kind = EventKind::job;
            event.fields = job;
            ring->publish(std::move(event), &record_);
        }
    }

    ~JobRecord() override {
        if (!record_.seq) return;
        if (auto ring = ring_.lock()) {
            Event removal = record_;
            removal.fields["state"] = JobState::Removed;
            removal.fields["reason"] = "";
            ring->publish(std::move(removal), &record_, true);
        }
    }

private:
    std::weak_ptr<EventRing> ring_;
    Event record_;
};

std::unique_ptr<JobPublication> EventRing::track_job() {
    return std::make_unique<JobRecord>(weak_from_this());
}

void EventRing::publish_frame(const AppEvent& app) {
    Event event;
    event.kind = EventKind::app;
    event.fields = app;
    publish(std::move(event), &state_->frame);
}

// Keep the record at a fixed address when the registry moves its cards.
// A dropped card withdraws its own publication even on an exceptional exit.
class EventRing::CardRecord final : public ApprovalPublication {
public:
    explicit CardRecord(std::weak_ptr<EventRing> ring) : ring_(std::move(ring)) {}

    void request(Event event) {
        if (auto ring = ring_.lock()) ring->publish(std::move(event), &record_);
    }

    void finish(ApprovalState state, const CommandResult& result) override {
        if (!record_.seq) return;
        if (auto ring = ring_.lock()) {
            Event end = record_;
            if (state != ApprovalState::Cancelled) end.origin = command_origin_name(CommandOrigin::ui);
            end.fields["state"] = state;
            end.fields["replacement"] = result.approval;
            if (state != ApprovalState::Allowed)
                end.fields["reason"] = result.approval.empty() ? result.error.message : "The reviewed content changed.";
            ring->publish(std::move(end), &record_, true);
        }
        record_.seq = 0;
    }

    ~CardRecord() override {
        if (record_.seq)
            finish(ApprovalState::Cancelled, CommandResult::failure(
                {}, Error(caliper_codes::kCommandCancelled, "The approval request was withdrawn.")));
    }

private:
    std::weak_ptr<EventRing> ring_;
    Event record_;
};

ApprovalRecord EventRing::request_approval(ApprovalEvent request, CommandOrigin origin) {
    auto record = std::make_unique<CardRecord>(weak_from_this());
    Event event;
    event.kind = EventKind::approval;
    event.origin = command_origin_name(origin);
    event.fields = request;
    record->request(std::move(event));
    return record;
}

EventRead EventRing::snapshot(const EventFilter& filter) const {
    EventRead out;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        out.cursor = (state_->end ? state_->end : state_->next) - 1;
        for (const Event* record : state_->records)
            if (matches(*record, filter)) out.events.push_back(*record);
    }
    // Owners can publish in any order. Clients read in publication order.
    std::sort(out.events.begin(), out.events.end(), [](const Event& a, const Event& b) { return a.seq < b.seq; });
    return out;
}

std::shared_ptr<const std::vector<JobEvent>> EventRing::job_snapshot() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (!state_->tray) {
        auto jobs = std::make_shared<std::vector<JobEvent>>();
        for (const auto* record : state_->records)
            if (record->kind == EventKind::job) jobs->push_back(record->fields.get<JobEvent>());
        state_->tray = std::move(jobs);
    }
    return state_->tray;
}

std::uint64_t EventRing::push(Event event) {
    return publish(std::move(event), nullptr);
}

std::uint64_t EventRing::publish(Event event, Event* record, bool remove) {
    std::uint64_t seq = 0;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (record && event.kind == EventKind::job) state_->tray.reset();
        if (remove) state_->records.erase(record);
        if (state_->closed) return 0;
        auto& retained = state_->retained[event.kind];
        if (record && record->seq) {
            if (event.kind == EventKind::app && record->fields == event.fields) return record->seq;
            // A progress value supersedes only the previous progress of this
            // job. Give it a new sequence so an earlier reader also sees it.
            if (event.kind == EventKind::job && event.fields["state"] == JobState::Progress &&
                record->fields["state"] == JobState::Progress) {
                retained.erase(record->seq);
                state_->events.erase(record->seq);
            }
        }
        event.seq = seq = state_->next++;
        event.time = command_utc_timestamp(std::chrono::system_clock::now());
        if (record && !remove) {
            *record = event;
            state_->records.insert(record);
        }
        retained.insert(seq);
        if (retained.size() > state_->capacity) {
            const auto oldest = *retained.begin();
            state_->evicted[event.kind] = oldest;
            state_->events.erase(oldest);
            retained.erase(retained.begin());
        }
        // The frame and the workers share the ring. Seal it in the same
        // turn as the session end, before a later publication can enter.
        if (event.kind == EventKind::session) {
            state_->closed = true;
            state_->end = seq;
        }
        state_->events.emplace(seq, std::move(event));
    }
    state_->changed.notify_all();
    return seq;
}

EventRead EventRing::read(std::uint64_t cursor, const EventFilter& filter, std::size_t limit) const {
    EventRead out;
    std::lock_guard<std::mutex> lock(state_->mutex);
    const std::uint64_t from = state_->start(cursor);
    const auto gap = state_->gap(filter);
    if (gap > from) out.lost = gap - from;
    out.cursor = from;
    for (auto it = state_->events.upper_bound(from); it != state_->events.end(); ++it) {
        const Event& e = it->second;
        if (matches(e, filter)) {
            if (out.events.size() >= limit) {
                out.more = true;
                break;
            }
            out.events.push_back(e);
        }
        out.cursor = e.seq;
    }
    out.ended = state_->closed && out.events.empty() && !out.lost;
    return out;
}

bool EventRing::wait(std::uint64_t cursor, const EventFilter& filter,
                     std::optional<std::chrono::steady_clock::time_point> deadline) const {
    return *wait_if_room(cursor, filter, deadline, static_cast<std::size_t>(-1));
}

std::optional<bool> EventRing::wait_if_room(std::uint64_t cursor, const EventFilter& filter,
                                            std::optional<std::chrono::steady_clock::time_point> deadline,
                                            std::size_t max_waiting, const std::atomic<bool>* cancelled) const {
    std::unique_lock<std::mutex> lock(state_->mutex);
    std::uint64_t scanned = state_->start(cursor);
    auto found = [&] {
        // Events dropped before this reader saw them may have matched: the
        // read that follows reports them as lost.
        if (scanned < state_->gap(filter)) return true;
        for (auto it = state_->events.rbegin(); it != state_->events.rend() && it->first > scanned; ++it)
            if (matches(it->second, filter)) return true;
        scanned = state_->next - 1;
        return false;
    };
    if (found()) return true;
    if (state_->closed) return false;
    if (state_->waiting.size() >= max_waiting) return std::nullopt;
    state_->waiting.push_back(&filter);
    const auto ready = [&] {
        return state_->closed || (cancelled && cancelled->load()) || found();
    };
    if (deadline) state_->changed.wait_until(lock, *deadline, ready);
    else state_->changed.wait(lock, ready);
    state_->waiting.erase(std::find(state_->waiting.begin(), state_->waiting.end(), &filter));
    return found();
}

void EventRing::cancel_wait(std::atomic<bool>& cancelled) {
    {
        // Serialize the signal with the predicate to avoid a lost wakeup.
        std::lock_guard<std::mutex> lock(state_->mutex);
        cancelled.store(true);
    }
    state_->changed.notify_all();
}

std::size_t EventRing::waiting(std::optional<EventKind> kind) const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    std::size_t n = 0;
    for (const EventFilter* f : state_->waiting)
        if (!kind || f->kinds.empty() || std::find(f->kinds.begin(), f->kinds.end(), *kind) != f->kinds.end()) ++n;
    return n;
}

std::uint64_t EventRing::latest() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->next - 1;
}

std::future<std::string> EventRing::read_async(CommandQueue& queue, CommandInvocation invocation,
                                                  std::shared_ptr<std::atomic<bool>> cancelled) {
    std::packaged_task<std::string()> read([this, &queue, cancelled = std::move(cancelled),
                                             inv = std::move(invocation)]() mutable {
        const auto id = inv.id;
        try {
            return command_result_text(wait_for_events(queue, *this, std::move(inv), cancelled.get()));
        } catch (...) {
            return command_result_text(CommandResult::failure(id, Error(caliper_codes::kCommandHandlerFailed, "events.wait failed.")));
        }
    });
    auto result = read.get_future();
    state_->readers.start(std::move(read));
    return result;
}

void EventRing::close() {
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->closed = true;
    }
    state_->changed.notify_all();
    end_session();
}

void EventRing::end_session() {
    // The session event sealed the ring and woke each reader before this call.
    state_->readers.join();
    Callers& c = callers();
    std::unique_lock<std::mutex> lock(c.mutex);
    c.left.wait(lock, [&] {
        const auto it = c.count.find(this);
        return it == c.count.end() || it->second == 0;
    });
    c.count.erase(this);
}

bool is_event_follow(const json& args) {
    const auto wait = wait_args(args);
    return wait.follow && !wait.snapshot;
}

namespace {

// The drain selects visible fields. Only the transport needs the text of an answer.
struct EventPage final : DeferredResult {
    json page;
    std::vector<EventReply> events;

    json write(Error& error) const override { return json::parse(write_text(error)); }

    std::string write_text(Error&) const override {
        std::string out = "{";
        for (const char* key : {cmd::EventsWaitResult::kSession, cmd::EventsWaitResult::kCursor,
                                cmd::EventsWaitResult::kLost, cmd::EventsWaitResult::kMore}) {
            out += '"';
            out += key;
            out += "\":";
            out += page.at(key).dump();
            out += ',';
        }
        out += '"';
        out += cmd::EventsWaitResult::kEvents;
        out += "\":[";
        for (const auto& item : events) {
            if (&item != &events.front()) out += ',';
            out += item.header.dump(-1, ' ', false, json::error_handler_t::replace);
            if (!item.answer) continue;
            out.pop_back();   // The header is a nonempty object.
            out += R"(,"result":)";
            out += item.answer->result_text();
            out += '}';
        }
        out += "]}";
        return out;
    }
};

// A cursor counts the events of one session. In the ring of another one, the same number selects other events.
Error cursor_refusal(const json& args, const EventRing& ring) {
    if (!args.contains("cursor")) return {};
    const auto session = args.find("session");
    if (session != args.end() && *session == ring.session()) return {};
    Error error(caliper_codes::kEventsOtherSession,
                "Read without a cursor because this cursor does not identify session " + ring.session() + ".",
                "args.session");
    error.session = ring.session();
    return error;
}

// One page of the ring for one reader. The ring is safe for each thread.
CommandOutput event_page(const CommandInvocation& reader, EventRing& ring, bool whole = false) {
    const WaitArgs w = wait_args(reader.args, reader.origin == CommandOrigin::viewer);
    if (w.filter.viewer && !w.filter.job)
        return CommandOutput::fail(Error(caliper_codes::kCommandNotAllowed, "A viewer follows its instrument list by job ID.", "args.job"));
    if (Error e = cursor_refusal(reader.args, ring)) return CommandOutput::fail(std::move(e));
    EventRead r = w.snapshot ? ring.snapshot(w.filter) : ring.read(w.cursor, w.filter, whole ? static_cast<std::size_t>(-1) : w.limit);
    if (r.ended) return CommandOutput::fail(Error(caliper_codes::kCommandShutdown, "The session ended, and no later event matches."));
    auto page = std::make_shared<EventPage>();
    page->page = {{cmd::EventsWaitResult::kSession, ring.session()},
                  {cmd::EventsWaitResult::kCursor, r.cursor},
                  {cmd::EventsWaitResult::kLost, r.lost},
                  {cmd::EventsWaitResult::kMore, r.more}};
    bool has_answer = false;
    for (const Event& e : r.events) {
        page->events.push_back(event_reply(e, &reader));
        if (page->events.back().answer) has_answer = true;
    }
    if (!has_answer) {
        auto& events = page->page[cmd::EventsWaitResult::kEvents] = json::array();
        for (auto& item : page->events) events.push_back(std::move(item.header));
        return CommandOutput::ok(std::move(page->page));
    }
    CommandOutput out;
    out.deferred = std::move(page);
    return out;
}

}  // namespace

CommandOutput events_wait_command(const CommandContext& context, EventRing& ring) {
    return event_page(context.invocation, ring);
}

Event session_end_event(const End& end) {
    Event e;
    e.kind = EventKind::session;
    e.fields = {{event_field::kEnd, end_reason_name(end.reason)}, {event_field::kReason, end.message}};
    return e;
}

EventWaitHold::EventWaitHold(const EventRing& ring) : ring_(&ring) {
    std::lock_guard<std::mutex> lock(callers().mutex);
    ++callers().count[ring_];
}

EventWaitHold::~EventWaitHold() {
    Callers& c = callers();
    {
        std::lock_guard<std::mutex> lock(c.mutex);
        --c.count[ring_];
    }
    c.left.notify_all();
}

namespace {

// One read through the queue, or from the ring after the start of the close.
CommandResult read_events(CommandQueue& queue, EventRing& ring, CommandInvocation reader,
                          std::optional<std::chrono::steady_clock::time_point> deadline,
                          const std::atomic<bool>* cancelled) {
    CommandResult answer = queue.submit(reader).get();
    if (answer.ok || answer.error.code != caliper_codes::kCommandShutdown) return answer;
    // The closed queue did not check the arguments. A kind that no event has
    // must stay an error and not select each kind.
    const CommandDescriptor& command = *find_command_descriptor("events.wait");
    if (reader.args.is_null()) reader.args = json::object();  // no arguments, as the dispatch reads them
    drop_null_optional_args(command.args, &reader.args);
    if (Error error = validate_command_value(command.args, reader.args, "args")) {
        error.code = caliper_codes::kCommandInvalidArgs;
        return CommandResult::failure(answer.id, std::move(error));
    }
    // Before the wait below, which reads the cursor.
    if (Error error = cursor_refusal(reader.args, ring)) return CommandResult::failure(answer.id, std::move(error));
    // One drain can add the last job end and the session end, and the owner
    // then releases the session. A further call can come too late, thus a
    // reader of the session end gets it in one answer with the job ends. This
    // answer ignores the event limit, as a snapshot does, because it must be
    // complete. The closed queue runs no command, thus the limit of waits does
    // not apply. The ring outlives this call, because its close waits for each
    // caller.
    const WaitArgs w = wait_args(reader.args, reader.origin == CommandOrigin::viewer);
    Event end;
    end.kind = EventKind::session;
    const EventFilter session{{EventKind::session}};
    const bool ended = !w.snapshot && matches(end, w.filter) &&
                       ring.wait_if_room(w.cursor, session, deadline, static_cast<std::size_t>(-1), cancelled).value_or(false);
    CommandOutput page = event_page(reader, ring, ended);
    if (page.error) return CommandResult::failure(answer.id, std::move(page.error));
    CommandResult out = CommandResult::success(answer.id, std::move(page.result));
    out.deferred = std::move(page.deferred);
    return out;
}

}  // namespace

CommandResult wait_for_events(CommandQueue& queue, EventRing& ring, CommandInvocation invocation,
                              const std::atomic<bool>* cancelled) {
    const EventWaitHold caller(ring);

    const WaitArgs w = wait_args(invocation.args, invocation.origin == CommandOrigin::viewer);
    std::optional<std::chrono::steady_clock::time_point> deadline;
    if (!w.follow) deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>(w.timeout_s));
    CommandResult first = read_events(queue, ring, invocation, deadline, cancelled);
    if (!first.ok || first.deferred || w.snapshot || (!w.follow && w.timeout_s <= 0.0) || !first.result().is_object()) return first;
    const auto events = first.result().find("events");
    if ((events != first.result().end() && events->is_array() && !events->empty()) ||
        first.result().value("lost", std::uint64_t(0)) > 0)
        return first;
    // Wait for a match after everything the first answer looked at, then ask
    // the same question again, which answers at once.
    const auto cursor = first.result().value("cursor", w.cursor);
    if (!ring.wait_if_room(cursor, w.filter, deadline, kMaxEventWaits, cancelled))
        return CommandResult::failure(
            first.id,
            Error(kEventsTooManyWaits,
                  std::to_string(kMaxEventWaits) +
                      " calls of events.wait wait already, the most at once; call again after one answers, or with "
                      "timeout_s 0, which answers at once.",
                  "timeout_s"));
    if (cancelled && cancelled->load()) return first;
    invocation.args["session"] = ring.session();
    invocation.args["cursor"] = cursor;
    return read_events(queue, ring, std::move(invocation), deadline, cancelled);
}

void note_journal_event(EventSink& sink, const JournalEvent& event, const std::string& instrument) {
    if (!event.ok) return;
    const bool history = event.event == event_verb::kUndo || event.event == event_verb::kRedo;
    if (!history && !(event.event == event_verb::kDo && changes_open_blueprint(event.name))) return;
    Event e;
    e.kind = EventKind::blueprint;
    e.origin = command_origin_name(event.origin);
    e.panel = history ? std::string() : blueprint_event_panel(event);
    e.fields = {{event_field::kCommand, event.name}, {event_field::kEvent, event.event}};
    if (!instrument.empty()) e.fields[event_field::kInstrument] = instrument;
    sink.push(std::move(e));
}

}  // namespace caliper_builder
