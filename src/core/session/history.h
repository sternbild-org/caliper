#pragma once
// caliper_builder: the recent steps that the app keeps for the sources of
// the open blueprint, and the time cursor over them
// (design/instrument-interface.md, section Time Transport).
//
// The app keeps each source's value after its longest reference-free prefix
// of steps, one value for each step, up to the source's depth (`history`,
// or 64 for a live tensor source without `from`). All retained runs share a budget. The
// active run shortens its largest rings first, and then evicts the oldest
// inactive runs when their data exceeds the remaining budget. Raw live
// snapshots survive blueprint changes and fill newly bound source rings: the
// raw ring of a view keeps the largest depth that any instrument of the open
// project requests for it, at least 64, from the attachment on (rule G3). The
// raw ring of a legacy evaluation view keeps its newest reply. An owned
// evaluation keeps one complete record at each declared step across its roles.
// Saved instruments recover their evaluation rings after another opens.
//
// The cursor is the built-in state "cursor": the step the panels show. It is
// live when a blueprint opens and then moves to each new step; held, it stays.
//
// Threads: the live transport appends on its receive thread, commands read and
// move the cursor on the command thread; every member function takes its own
// lock. The session creates one StepHistory (Session::history()), and
// history.cpp defines it.
//
// The step history also keeps the versions of each published resource of
// the open blueprint's programs, under "<program>/<resource>"
// (design/programmable-graphics.md, Kept Versions), beside the sources'
// kept steps, so that the step cursor scrubs them too.
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/loaders/tensor.h>
#include <core/session/kept_steps.h>
#include <core/session/evaluation_scope.h>
#include <core/blueprint/blueprint.h>

namespace caliper_builder {

class ValueStore;

inline constexpr std::int64_t kDefaultLiveDepth = 64;
// Total history memory budget floor: 768 MiB (512 MiB published resources +
// 256 MiB step sources). At runtime StepHistory scales as 2% of physical RAM
// with this floor and no upper ceiling; override with CALIPER_HISTORY_BUDGET.
inline constexpr std::uint64_t kHistoryBudgetFloorBytes = std::uint64_t(768) << 20;
inline constexpr std::uint64_t kHistoryBudgetBytes = kHistoryBudgetFloorBytes;
std::uint64_t history_budget_bytes();
std::uint64_t history_budget_bytes(std::uint64_t ram_bytes);
// The most that one source keeps is 128 MiB. A raw
// activation of 512 by 4096 values (8 MiB a step) thus keeps 16 steps and
// leaves the rest of the budget to the other sources; a reduce step before
// the source's history point keeps more.
inline constexpr std::uint64_t kHistorySourceBytes = std::uint64_t(128) << 20;

// The kept versions of one published resource: `keep` of the piece's
// resource, 256 when absent and at most 4,096.
inline constexpr std::uint32_t kResourceKeepDefault = 256;
inline constexpr std::uint32_t kResourceKeepMax = 4096;
// All resources together keep at most 512 MiB. Sources share at least the
// remaining 256 MiB. Over the resource limit, the
// largest rings thin first, then rings drop their oldest versions down to
// one each, and a version that still does not fit is not kept.
inline constexpr std::uint64_t kHistoryResourceBytes = blueprint::piece_limits::kPublishedBytesMax;
// The resources that the history keeps for one program, as many as a piece
// has, and for all programs together, as many as 16 programs of a producer
// (CALIPER_NET_MAX_PROGRAMS) publish. A version of another resource is not kept.
inline constexpr std::size_t kResourceRingsPerProgram = blueprint::piece_limits::kResources;
inline constexpr std::size_t kResourceRingsMax = 16 * kResourceRingsPerProgram;

// One field of a resource's element as program.read gives it: its WGSL type
// (f32, i32, u32, vec2<f32>, vec4<f32>, vec2<u32> or vec4<u32>) and its byte
// offset in the element.
struct ResourceField {
    std::string name;
    std::string type;
    std::uint32_t offset = 0;
};

// One version of a published resource: the valid elements that a derive pass
// wrote at a step of the run, as RESOURCE carried them.
struct ResourceVersion {
    std::int64_t step = 0;
    std::uint32_t count = 0;                 // valid elements
    std::uint32_t stride = 0;                // bytes of one element
    std::uint32_t width = 0, height = 0;     // a texture's size; 0 for a buffer
    std::string format;                      // a texture's format; empty for rgba8unorm or a buffer
    std::optional<std::uint32_t> elements;   // a buffer of narrow elements: their count; count holds the words
    std::shared_ptr<const std::vector<std::uint8_t>> bytes;   // count * stride bytes, shared with readers
    // The history's number of the version, which differs for a version that
    // replaces another at the same step (append_resource() sets it).
    std::uint64_t serial = 0;
    std::uint64_t nbytes() const { return bytes ? bytes->size() : 0; }
};

// Native prefetch uses the versions that were present at publication.
using ResourceFrames = std::map<std::string, std::shared_ptr<const std::vector<ResourceVersion>>>;

// What one resource keeps, for program.read.
struct KeptResource {
    std::string key;                         // "<program>/<resource>"
    std::int64_t first = 0, last = 0;        // the oldest and newest kept step
    std::int64_t versions = 0;
    std::uint32_t keep = kResourceKeepDefault;
    std::int64_t stride = 0;                 // the thinning stride in steps; 0 while every version is kept
    std::uint64_t bytes = 0;
    std::vector<ResourceField> fields;       // the element's fields; empty when not known
};

// The fields of the cursor (design/instrument-interface.md, Cursor).
struct CursorState {
    std::int64_t step = 0;
    std::int64_t first = 0;     // the oldest step that any source keeps
    std::int64_t latest = 0;    // the newest step that the app received
    bool live = true;
    bool playing = false;
    double speed = 10;          // steps per second of play, 0.1 to 1,000
};
nlohmann::json cursor_json(const CursorState& cursor);

struct CursorSteps {
    CursorState cursor;
    KeptSteps kept;   // the steps of StepHistory::kept_steps()
};

// What a reader has of a window from its last read: values of one shape, with no kept step left out between them.
struct WindowPart {
    RingMark mark;                    // of that read, with the newest step that the reader has
    std::int64_t first = 0;           // the oldest step that the reader has
    DType dtype = DType::f32;         // of each value
    std::vector<std::int64_t> shape;
};
// A window as such a reader gets it.
struct WindowRead {
    std::size_t count = 0;            // the values of the window
    std::int64_t first = 0;           // its oldest step
    bool all = true;                  // `values` is the complete window, thus the reader drops what it has
    std::optional<std::int64_t> from; // else what the reader has from this step on is out of date
    std::vector<std::pair<std::int64_t, TensorData>> values;   // what the reader does not have, oldest first
    RingMark mark;
};

// The cursor that the arguments of cursor.set ask for, from `cursor`. A step or play holds the view unless `live`
// says otherwise, and `live` = true wins over both.
CursorState cursor_wanted(CursorState cursor, const nlohmann::json& args);

// The cursor's moves over a sorted list of kept steps, as StepHistory makes them, for a host that keeps
// its steps elsewhere (the browser's mirror of the session): the kept step nearest a step (the older one
// on a tie), cursor.set, a move by `count` kept steps, and a playing cursor advanced by a frame's time,
// which goes live at `latest`. `play` holds the fraction of a step that a playing cursor has advanced.
// The caller then keeps the cursor within its first and latest steps.
std::int64_t nearest_kept_step(const KeptSteps& kept, std::int64_t step);
void cursor_set(const KeptSteps& kept, const CursorState& wanted, CursorState* cursor, double* play);
void cursor_step(const KeptSteps& kept, std::int64_t count, CursorState* cursor, double* play);
void cursor_tick(double seconds, CursorState* cursor, double* play);

// The depth that the sources of `blueprint` request for each live catalog id,
// the largest of the sources that read it (history_depth() of each source that
// keeps steps), for StepHistory::retain_depths().
std::map<std::string, std::int64_t> requested_depths(const blueprint::Blueprint& blueprint);

// What one source keeps, for cursor.get.
struct KeptSource {
    std::string id;
    std::int64_t first = 0, last = 0;     // the oldest and newest kept step
    std::int64_t steps = 0;               // how many it keeps now
    std::int64_t requested = 0;           // its depth before the budget
    std::uint64_t bytes = 0;
    // Why it keeps fewer steps than it requests, naming the source and the
    // reduce step that keeps more; empty when it keeps them all.
    std::string note;
};

// What a page reads from the step history and how it moves the cursor: the calls of the blueprint
// runtime and of the references (chain_hooks.h). StepHistory is the app's form; a host that keeps
// no steps of its own can give another. The calls are those of StepHistory below.
class StepHistorySource {
public:
    virtual ~StepHistorySource() = default;
    virtual std::string run() const = 0;
    virtual std::optional<ResourceVersion> resource_at(const std::string& key, std::int64_t step) const = 0;
    virtual std::vector<ResourceVersion> resource_versions(const std::string& key) const = 0;
    virtual std::vector<KeptResource> kept_resources() const = 0;
    virtual std::optional<std::pair<std::int64_t, TensorData>> at(const std::string& source, std::int64_t step) const = 0;
    virtual std::optional<RetainedEvaluation> evaluation_at(const std::string& catalog, std::int64_t step) const {
        const auto value = at(catalog, step);
        if (!value) return std::nullopt;
        return RetainedEvaluation{value->first, 1, value->second};
    }
    // The window of the newest `limit` kept values of `source` from `lo` to `hi`, both included, for a reader that has
    // the part `has` of it. All values have the shape of the newest one, thus the window starts after the newest
    // value of another shape.
    virtual WindowRead read_window(const std::string& source, std::int64_t lo, std::int64_t hi, std::size_t limit,
                                   const WindowPart* has) const = 0;
    // The kept values of `source` from `lo` to `hi`, oldest first, for a reader that has none of them.
    std::vector<std::pair<std::int64_t, TensorData>> window(const std::string& source, std::int64_t lo, std::int64_t hi) const {
        return read_window(source, lo, hi, std::numeric_limits<std::size_t>::max(), nullptr).values;
    }
    virtual KeptSteps kept_steps() const = 0;
    virtual CursorState cursor() const = 0;
    // The cursor for the data in the frame. A remote frame can lag behind a local cursor move.
    virtual CursorState frame_cursor() const { return cursor(); }
    virtual CursorState set_cursor(const CursorState& wanted) = 0;
    virtual CursorState step_cursor(std::int64_t count) = 0;
    virtual void tick(double seconds) = 0;
    // A copy of the kept steps and the cursor (StepHistory::clone()).
    virtual std::unique_ptr<StepHistorySource> copy() const = 0;
};

// The corrections of one update of a stamped live series: each step that an
// overlapping message changed, with the last value that the series now has at
// that step, or no value when the step is gone.
struct SeriesCorrections {
    std::map<std::int64_t, std::optional<float>> values;
};

// What sync_series() reports of one stamped live series.
struct SeriesSync {
    // The first step that a ring keeps when the budget gives it fewer steps than it
    // requests and than the series has; nullopt when no ring is cut short.
    std::optional<std::int64_t> budget_first;
    // The oldest step that every ring over the series keeps; nullopt when a ring is empty.
    std::optional<std::int64_t> first_kept;
    // A new epoch began after the caller read `seen_epoch`: nothing was written.
    bool skipped = false;
};

// One instrument that a window shows (StepHistory::show()). `key` names it in the session.
// With `edit`, the blueprint is a staged edit of the instrument `key`, which comes before it
// in the list. The edit has its own rings only for the sources that it changes. It reads the
// other sources from the instrument, thus it adds nothing to the budget for them.
struct HistoryInstrument {
    std::string key;
    blueprint::Blueprint blueprint;
    std::shared_ptr<const ValueStore> values;
    bool edit = false;
};

class InstrumentHistory;

class StepHistory : public StepHistorySource {
public:
    explicit StepHistory(std::uint64_t budget_bytes = history_budget_bytes());
    ~StepHistory();
    StepHistory(const StepHistory&) = delete;
    StepHistory& operator=(const StepHistory&) = delete;

    // The total byte budget this history shares across sources and published
    // resources.
    std::uint64_t budget_bytes() const;

    // The instruments that windows show. The first one is the instrument of the app
    // window: the reads of this class are its reads, and its transport sets the speed.
    // InstrumentHistory reads for each other one. Two instruments can use one source ID.
    // Each source gets its depth and history point from its blueprint, keeps what still
    // fits and clears what changed. The evaluation rings of an instrument with a key stay
    // when no window shows it, and the budget drops them first. Other source rings
    // rebuild from the raw snapshots kept while the instrument was closed.
    // The versions of a resource of a program that no shown blueprint has, or
    // that pins another piece, are dropped. Copies keep the resolved cursor range.
    void show(std::vector<HistoryInstrument> instruments);
    // The key of the instrument of the app window.
    std::string instrument() const;
    // The evaluation rings of an instrument that no window shows end, in each run.
    void forget(const std::string& instrument);
    // Shows one instrument. When supplied, values must outlive this history.
    void configure(const blueprint::Blueprint& blueprint, const std::string& instrument_id = {},
                   const ValueStore* values = nullptr);
    // Compute programs that serve other instruments of this workspace keep
    // their published versions across blueprint changes, within the same budget.
    void retain_programs(const std::vector<blueprint::Program>& programs);
    // The largest depth that any instrument of the open project requests for
    // each live catalog id (requested_depths() of each saved blueprint): the
    // raw ring of that view keeps at least that many steps, from the
    // attachment on and while the instrument is closed, so that opening it
    // fills its rings with every step it asks for (rule G3). The raw ring of
    // an evaluation view keeps only its newest reply, because no ring seeds
    // from it.
    void retain_depths(std::map<std::string, std::int64_t> depths);
    // Select a managed run. Inactive runs share this history's memory budget.
    // The oldest inactive run is evicted when the combined data exceeds it.
    void select_run(const std::string& run);
    std::string run() const override;
    std::uint64_t retained_bytes() const;
    struct RetainedView {
        std::int64_t step = 0;
        TensorData value;
        std::uint32_t kind = 0;
        std::vector<std::string> dims;
    };
    std::map<std::string, RetainedView> latest_views() const;
    // Clear the active run and all inactive runs.
    void clear();

    // A new value of a live view at a step: the stamp's step, else the run's
    // step at arrival. A later value at the same step replaces the sample.
    // Only a change of run or attachment changes the history epoch.
    void append(const std::string& catalog_id, std::int64_t step, const TensorData& value);
    // The newest value of a live series at a step. A series keeps its own
    // ring of values without their steps, so only a source over it that
    // states `history` keeps these, as 0-d values, and a window over that
    // source gives each value with its step.
    void append_series(const std::string& catalog_id, std::int64_t step, double value);

    // Retains an attached view before any blueprint binds it. Raw snapshots
    // share the source and total budgets and survive blueprint changes.
    // A series retains its newest scalar. configure() fills new source rings
    // from these snapshots, with the source's transforms and history depth.
    void append_view(const std::string& catalog_id, std::int64_t step,
                     const TensorData& value, bool series = false,
                     std::uint32_t kind = 0, std::vector<std::string> dims = {});
    // Reserve the payload of incomplete columns before assembly. Completed
    // tensors move from this reservation into the raw view under the same lock.
    bool reserve_frames(const std::string& catalog_id, std::uint64_t bytes);
    // Fill the archive from stamped frames, also when newer snapshots arrived
    // first. Backfill never starts an epoch or changes the live append boundary.
    void refill_view(const std::string& catalog_id, std::uint32_t kind,
                     const std::map<std::int64_t, TensorData>& frames, std::uint64_t pending_bytes);
    void forget_view(const std::string& catalog_id);
    // select_run() and clear() advance the epoch. A frame can submit its
    // samples only to the history it read before it examined the series.
    std::uint64_t epoch() const;
    // Apply corrections and append stamped samples under one lock. Ignore
    // INT64_MIN (no stamp). Return false for a frame of a previous epoch.
    bool series_events(const std::string& catalog_id, std::uint32_t kind,
                       const SeriesCorrections& corrections, const std::vector<std::int64_t>& tail,
                       const std::vector<float>& tail_values, std::uint64_t seen_epoch);
    // Gives each ring over a stamped live series (the raw ring and each source
    // that states `history`) the series' content: `steps` ascending without
    // repeats, one value for each step of the current epoch. Entries from
    // `changed_from` on are new or changed since the last call. A ring that
    // already holds the entries before `changed_from` receives the rest. Any
    // other ring (a new or deeper ring) receives all of the content. The call erases nothing: series_events() keeps each
    // appended value and erases steps that a correction takes away, so this call only refills. `changed_from` ==
    // steps.size() only checks the rings, at the cost of a few lookups.
    // `seen_epoch` is epoch() as the caller read it when it made the content:
    // when the owner changed the run or attachment, the
    // content can hold values of the epoch before, so nothing is written.
    SeriesSync sync_series(const std::string& catalog_id, std::uint32_t kind,
                           const std::vector<std::int64_t>& steps, const std::vector<float>& values,
                           std::size_t changed_from, std::uint64_t seen_epoch);

    // A new version of the resource `resource` of the program `program`, an
    // instance of a piece in the open blueprint (else the version is not kept), up
    // to kResourceRingsPerProgram resources of a program and kResourceRingsMax
    // of all programs; the version gets a new serial.
    // `keep` is the piece's `keep` for it (0: kResourceKeepDefault), and
    // `fields` its element's fields. When
    // the ring holds `keep` versions or kHistorySourceBytes, every second
    // kept version is dropped, and from then on a version is kept only when
    // its step is at least twice the former stride after the newest kept
    // one; the newest version is always there until a later one replaces it.
    // Thus the kept versions span the whole run evenly.
    void append_resource(const std::string& program, const std::string& resource, std::uint32_t keep,
                         std::vector<ResourceField> fields, ResourceVersion version);
    // The newest kept version of "<program>/<resource>" at or before `step`. This read and the next two
    // have the program IDs of the instrument, and append_resource() has the ones of the script.
    std::optional<ResourceVersion> resource_at(const std::string& key, std::int64_t step) const override;
    std::vector<ResourceVersion> resource_versions(const std::string& key) const override;
    // What each resource keeps, by key.
    std::vector<KeptResource> kept_resources() const override;

    // The newest kept value of `source` at or before `step`.
    std::optional<std::pair<std::int64_t, TensorData>> at(const std::string& source, std::int64_t step) const override;
    std::optional<RetainedEvaluation> evaluation_at(const std::string& catalog, std::int64_t step) const override;
    WindowRead read_window(const std::string& source, std::int64_t lo, std::int64_t hi, std::size_t limit,
                           const WindowPart* has) const override;
    // The window also needs the newest stamps of raw views for panel freshness.
    std::vector<KeptSource> kept(std::map<std::string, std::int64_t>* latest = nullptr) const;
    // The union of kept source and resource steps within the usable range.
    // A required UI window limits the range to steps all timed bindings can serve.
    // The history owns the list. A list that a reader has never changes, and a change of the kept steps gives the
    // next read another version.
    KeptSteps kept_steps() const override;
    // The kept steps that the reads of the list and of windows went over until now, for a test of the work of a frame.
    std::uint64_t visited_steps() const;

    // The session has one wanted step, with live, play and speed. A cursor command, play
    // or a new run changes it. Each instrument reads it within the steps that it can
    // serve, and a read changes nothing.
    CursorState cursor() const override;
    // The cursor and the kept steps of one moment, for a published frame. The network thread adds steps at any time,
    // thus a cursor() and a kept_steps() after it can differ by a step.
    CursorSteps cursor_steps() const;
    // Moves the cursor as cursor.set does; a step outside the kept steps
    // goes to the nearest kept step. Returns the cursor it took.
    CursorState set_cursor(const CursorState& wanted) override;
    // Moves the cursor by `count` kept steps.
    CursorState step_cursor(std::int64_t count) override;
    // Advances a playing cursor by the frame's time; at the newest step it
    // becomes live. Called once a frame.
    void tick(double seconds) override;

    // A frame reads one version of all instruments. A receiver can replace any value while
    // the frame calls a provider. The frame releases the view after resolution.
    std::unique_ptr<StepHistory> read_view() const;
    // The retained, stamped tensor of a catalog and its publication number. Series keep only
    // scalar samples here and get their full array from the provider.
    struct Root {
        std::int64_t step;
        TensorData value;
        std::uint64_t revision;
    };
    std::optional<Root> retained_root(const std::string& catalog) const;
    // A first stamped copy can reach the provider after a frame took its view.
    bool arrived_after_read(const std::string& catalog) const;

    // Clones kept step rings, resource rings, and cursor state into an isolated
    // StepHistory (used by non-mutating offscreen gesture replay). With `instrument`,
    // the copy has that shown instrument as the one of its app window.
    std::unique_ptr<StepHistory> clone() const;
    std::unique_ptr<StepHistory> clone(const std::string& instrument) const;
    std::unique_ptr<StepHistorySource> copy() const override;

private:
    friend struct AcceptedEvaluations;
    friend class InstrumentHistory;

    void append_to(const std::string& catalog_id, std::int64_t step, const TensorData& value,
                   bool declared_only, bool retain_view = false,
                   std::uint32_t kind = 0, std::vector<std::string> dims = {});

    struct Impl;
    // A view keeps the owner alive until it returns its read under the history lock.
    std::shared_ptr<Impl> impl_;
};

// The step history as one shown instrument reads it: its own sources, and the data that
// all instruments share. An instrument that no window shows reads the shared data only.
class InstrumentHistory final : public StepHistorySource {
public:
    // With `edit`, the reader reads as the staged edit of the instrument `key`.
    InstrumentHistory(StepHistory& history, const std::string& key, bool edit = false);
    StepHistory& history() const { return history_; }
    // The name of the part that it reads, for StepHistory::clone().
    const std::string& key() const { return key_; }

    std::string run() const override { return history_.run(); }
    std::optional<ResourceVersion> resource_at(const std::string& key, std::int64_t step) const override;
    std::vector<ResourceVersion> resource_versions(const std::string& key) const override;
    std::vector<KeptResource> kept_resources() const override;
    // Capture the metadata and version at the cursor together for the given program pins.
    std::vector<std::pair<KeptResource, ResourceVersion>> resources_at(
        const std::map<std::string, std::string>& pins, std::int64_t step, ResourceFrames& frames) const;
    std::optional<std::pair<std::int64_t, TensorData>> at(const std::string& source, std::int64_t step) const override;
    std::optional<RetainedEvaluation> evaluation_at(const std::string& catalog, std::int64_t step) const override {
        return history_.evaluation_at(catalog, step);
    }
    WindowRead read_window(const std::string& source, std::int64_t lo, std::int64_t hi, std::size_t limit,
                           const WindowPart* has) const override;
    std::vector<KeptSource> kept(std::map<std::string, std::int64_t>* latest = nullptr) const;
    KeptSteps kept_steps() const override;
    CursorState cursor() const override;
    CursorSteps cursor_steps() const;
    CursorState set_cursor(const CursorState& wanted) override;
    CursorState step_cursor(std::int64_t count) override;
    void tick(double seconds) override { history_.tick(seconds); }
    std::unique_ptr<StepHistorySource> copy() const override { return history_.clone(key_); }

private:
    StepHistory& history_;
    const std::string key_;
};

}  // namespace caliper_builder
