// live_programs.h: the app's side of GPU programs (design/gpu-programs.md,
// Wire Path, Attachment and Program Status); host-internal.
//
// ProgramSync keeps the programs of the attached script equal to the programs
// that the app wants, by id and hash. Once per frame it sends PROGRAM set for
// a new or changed program and remove for a removed one, sends each program
// again after an attachment (a new program_epoch() of the stream), removes a
// program that the script reports and the app does not want, and turns the
// script's PROGRAM_STATE into one record for each wanted program and into the
// changes that the `program` event reports (compiled, refused, stopped). It
// holds no builder type, so libcaliper keeps no dependency on the builder, and
// the tests drive it through a fake ProgramLink.
//
// AppProgramHost (only with CALIPER_WITH_BUILDER) is the builder session's
// ProgramHost over a ProgramSync: show() makes the wanted programs from the
// instruments that a window shows, status() gives the status items of program.status, and pump()
// runs the sync once per frame and pushes the program events.
//
// An instance of a piece (design/programmable-graphics.md, Program
// Instances) goes out as the instance form of PROGRAM set, with its sections
// resolved, only to a script that takes pieces (capability "resources"); the
// app's host also moves each RESOURCE version the stream received into the
// session's step history.
//
// Threads: want(), poll() and take_changes() run on the frame thread;
// records() may run on any thread.
#pragma once
#include "protocol/caliper_codes.gen.h"
#include "runtime/live/live_net_source.h"
#include "core/names_gen.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace caliper_live {

class Attachment;

// One program that the app wants the script to run.
struct WantedProgram {
    std::string id;
    std::string kind;                  // "geometry", "pixels", "tensor", or "operator" for a built-in operator
    std::string panel;                 // geometry: the target scene panel's id; "" otherwise
    std::string scene;                 // geometry: that panel's scene name; "" otherwise
    std::string wgsl;
    std::string sha256;                // of wgsl, lowercase hex
    caliper_net::Json declaration;     // the declaration without wgsl and without params
    // The values of the uniform `params` by name, null when the program has
    // none. A change of the values alone goes out as PROGRAM op params, and a
    // set carries the values of its time in its declaration.
    caliper_net::Json params;
    // Set when the app refuses the program before it sends it: the record
    // shows it as refused and nothing goes out. The code
    // program.needs_review (kNeedsReview) holds back a program of a foreign
    // blueprint whose hash nobody reviewed: the record shows the state review,
    // without an error, and nothing goes out either.
    std::string refused_code, refused_message;
    // An instance of a piece, when `piece` is an object: the pin {name,
    // version, hash}, the manifest, the bindings, the segments of `common`,
    // and the sections with the imports resolved. `sha256` then holds the 64
    // hex digits of the piece's hash, and `declaration`, `wgsl` and `scene`
    // stay empty.
    caliper_net::Json piece, manifest, bind, segments;
    std::string common, derive, draw;
    bool instance() const { return piece.is_object(); }
};

// Where a ProgramSync sends and reads: the attached stream in the app, a fake
// in the tests.
class ProgramLink {
public:
    virtual ~ProgramLink() = default;
    // Whether a PROGRAM may go out now.
    virtual bool ready() = 0;
    // Grows with each attachment after which the script may hold none of the
    // programs sent before.
    virtual uint64_t epoch() = 0;
    // Sends `msg` (its request_id is set by the link); the request id, or 0
    // when it did not go out.
    virtual uint32_t send(caliper_net::wire::Program msg) = 0;
    // The script's answers since the last call, oldest first.
    virtual std::vector<ProgramAnswer> take() = 0;
    // Whether the script takes instances of pieces (capability "resources").
    virtual bool takes_pieces() { return false; }
    // The RESOURCE versions the stream received since the last call.
    virtual std::vector<ReceivedResource> take_resources() { return {}; }
};

// The ProgramLink of an Attachment's network stream; not ready while the
// attachment holds no network stream.
class AttachmentProgramLink final : public ProgramLink {
public:
    explicit AttachmentProgramLink(const Attachment& attachment) : attachment_(attachment) {}
    bool ready() override;
    uint64_t epoch() override;
    uint32_t send(caliper_net::wire::Program msg) override;
    std::vector<ProgramAnswer> take() override;
    bool takes_pieces() override;
    std::vector<ReceivedResource> take_resources() override;

private:
    NetSource* source() const;
    const Attachment& attachment_;
};

// The refusal of a program of a foreign blueprint whose hash is not in
// provenance.reviewed (design/gpu-programs.md, Provenance): its state is
// review, and it never goes out to the script, which would compile it and
// relay its draw half to the viewers. The same string as
// caliper_builder::programs::kProgramNeedsReview, which this part of the
// header cannot include.
inline constexpr const char* kNeedsReview = caliper_codes::kProgramNeedsReview;

// One wanted program as the app shows it.
struct ProgramRecord {
    WantedProgram want;
    std::string host = "none";         // "script" once the script reported the program
    std::string state = "waiting";     // the status item's state, or waiting
    caliper_net::Json item;            // the script's latest status item; null before it
    std::string error_code;            // the last error: the item's, a refusal's or the app's
    std::string error_message;
    uint32_t line = 0, column = 0;
    std::string warning_code;          // the active warning while running (e.g. program.over_budget)
    std::string warning_message;
    uint32_t warning_line = 0, warning_column = 0;

    // The app refuses the program itself, with the reason in `want`: nothing of the script applies.
    void refuse() {
        const bool review = want.refused_code == kNeedsReview;
        host = "none";
        item = caliper_net::Json();
        state = review ? "review" : "refused";
        error_code = review ? std::string() : want.refused_code;
        error_message = review ? std::string() : want.refused_message;
        line = column = 0;
        warning_code.clear();
        warning_message.clear();
        warning_line = warning_column = 0;
    }
};

// A change of a program that its `program` event reports.
struct ProgramChange {
    std::string id;
    std::string change;                // "compiled", "warned", "failed", "refused" or "stopped"
    caliper_net::Json failure{};        // the diagnostic at the time of a failure
};

class ProgramSync {
public:
    // The sends of one program in one epoch with the same hash, at most: a
    // script that keeps dropping a program does not make the app resend it
    // without end.
    static constexpr int kMaxSends = 3;

    // The programs to run, in the blueprint's order. Frame thread.
    void want(std::vector<WantedProgram> programs);
    // Sends what differs, reads the answers and updates the records. Frame
    // thread, once per frame; it never waits.
    void poll(ProgramLink& link);
    // One record for each wanted program, in their order. Any thread.
    std::vector<ProgramRecord> records() const;
    std::set<std::string> stopped_programs() const;
    // The changes since the last call, oldest first. Frame thread.
    std::vector<ProgramChange> take_changes();

private:
    struct Entry {
        ProgramRecord rec;
        std::string sent_sha;          // the hash sent in this epoch; "" when none
        int sends = 0;                 // sets of sent_sha in this epoch
        uint32_t pending = 0;          // the request id of the last set
        std::string seen;              // "<state>/<error code>/<warning code>/<sha256>" of the last change
        std::string seen_state, seen_sha, seen_warning, seen_error;
        uint64_t seen_failed_passes = 0;
        std::string seen_failure;
        bool params_dirty = false;     // the values changed after the set of this epoch
        uint32_t params_request = 0;   // the request id of the last values
        bool limit_refused = false;    // the error `limit` refused the last set
    };
    void apply_item(const caliper_net::Json& item);
    void apply_refusal(uint32_t request, const ProgramAnswer& a);
    void note_change(Entry& e);
    Entry* find(const std::string& id);

    mutable std::mutex mu_;            // guards entries_ for records()
    std::vector<Entry> entries_;
    std::vector<std::string> removing_;   // ids to remove from the script
    std::map<uint32_t, std::string> removals_;   // the removals without an answer, by request id
    std::vector<ProgramChange> changes_;
    uint64_t epoch_ = 0;
    bool was_ready_ = false;
};

// ---- ProgramSync, inline so that a test with the builder and without libcaliper links it ------------------------------------------------------------------------------

namespace program_sync_detail {

inline std::string str_of(const caliper_net::Json& o, const char* key) {
    const caliper_net::Json* j = o.is_object() ? o.find(key) : nullptr;
    return j && j->is_string() ? j->as_string() : std::string();
}

inline uint32_t u32_of(const caliper_net::Json& o, const char* key) {
    uint64_t v = 0;
    const caliper_net::Json* j = o.is_object() ? o.find(key) : nullptr;
    return j && j->get_u64(&v) && v <= 0xffffffffull ? static_cast<uint32_t>(v) : 0;
}

}  // namespace program_sync_detail

inline ProgramSync::Entry* ProgramSync::find(const std::string& id) {
    for (Entry& e : entries_)
        if (e.rec.want.id == id) return &e;
    return nullptr;
}

inline void ProgramSync::want(std::vector<WantedProgram> programs) {
    std::lock_guard<std::mutex> g(mu_);
    std::vector<Entry> next;
    next.reserve(programs.size());
    // For each wanted program: whether the script may hold an earlier version of it, and whether
    // the app refused that earlier version itself.
    std::vector<char> was_out(programs.size(), 0), was_refused(programs.size(), 0);
    for (WantedProgram& w : programs) {
        Entry e;
        if (Entry* old = find(w.id)) {
            was_out[next.size()] = old->rec.host == "script" || !old->sent_sha.empty();
            was_refused[next.size()] = !old->rec.want.refused_code.empty();
            e = *old;
            if (old->rec.want.sha256 != w.sha256 || old->rec.want.declaration != w.declaration ||
                old->rec.want.scene != w.scene || old->rec.want.piece != w.piece || old->rec.want.bind != w.bind ||
                old->rec.want.panel != w.panel || old->rec.want.manifest != w.manifest) {
                e.sent_sha.clear();   // changed: send it again
                e.sends = 0;
                e.pending = 0;
                e.params_dirty = false;
            } else if (old->rec.want.params != w.params && !e.sent_sha.empty()) {
                e.params_dirty = true;   // only the values: PROGRAM op params, no new set
            }
        }
        e.rec.want = std::move(w);
        next.push_back(std::move(e));
    }
    for (const Entry& old : entries_) {
        const bool kept = std::any_of(next.begin(), next.end(),
                                      [&](const Entry& e) { return e.rec.want.id == old.rec.want.id; });
        if (!kept && (old.rec.host == "script" || !old.sent_sha.empty()) &&
            std::find(removing_.begin(), removing_.end(), old.rec.want.id) == removing_.end())
            removing_.push_back(old.rec.want.id);
    }
    entries_ = std::move(next);
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        Entry& e = entries_[i];
        // A program the app refuses itself never goes out, and the script
        // removes an earlier version of it, even one sent and not yet
        // reported; a removal of the same id that was queued before is
        // dropped once it is wanted again.
        removing_.erase(std::remove(removing_.begin(), removing_.end(), e.rec.want.id), removing_.end());
        if (e.rec.want.refused_code.empty() && was_refused[i]) {
            // The app's own refusal ended (a review, say): the program waits to go out.
            e.rec.host = "none";
            e.rec.item = caliper_net::Json();
            e.rec.state = "waiting";
            e.rec.error_code.clear();
            e.rec.error_message.clear();
            e.rec.line = e.rec.column = 0;
            e.rec.warning_code.clear();
            e.rec.warning_message.clear();
            e.rec.warning_line = e.rec.warning_column = 0;
            note_change(e);
        }
        if (!e.rec.want.refused_code.empty()) {
            if (e.rec.host == "script" || !e.sent_sha.empty() || was_out[i]) removing_.push_back(e.rec.want.id);
            e.sent_sha.clear();
            e.pending = 0;
            e.rec.refuse();
            note_change(e);
        }
    }
}

inline void ProgramSync::note_change(Entry& e) {
    const std::string sha = program_sync_detail::str_of(e.rec.item, "sha256");
    const std::string key = e.rec.state + "/" + e.rec.error_code + "/" + e.rec.warning_code + "/" + sha;
    const auto* last_failure = e.rec.item.find("last_failure");
    const std::string failure_key = last_failure && last_failure->is_object() ? last_failure->dump() : "";
    uint64_t failed_passes = 0;
    if (const auto* count = e.rec.item.find("failed_passes")) count->get_u64(&failed_passes);
    const bool new_failure = !failure_key.empty() &&
        (failed_passes != e.seen_failed_passes || failure_key != e.seen_failure || sha != e.seen_sha);
    if (key == e.seen && !new_failure) return;
    e.seen_failed_passes = failed_passes;
    e.seen_failure = failure_key;
    const std::string before = e.seen_state, before_sha = e.seen_sha, before_warn = e.seen_warning,
                      before_error = e.seen_error;
    e.seen = key;
    e.seen_state = e.rec.state;
    e.seen_sha = sha;
    e.seen_warning = e.rec.warning_code;
    e.seen_error = e.rec.error_code;
    const std::string& st = e.rec.state;
    const bool ok = st == "compiled" || st == "running";
    const bool was_ok = before == "compiled" || before == "running";
    if (st == "refused" || st == "stopped") changes_.push_back({e.rec.want.id, st});
    else if (ok && (!was_ok || sha != before_sha)) changes_.push_back({e.rec.want.id, "compiled"});
    if (ok && !e.rec.warning_code.empty() && e.rec.warning_code != before_warn)
        changes_.push_back({e.rec.want.id, "warned"});
    // A failed pass (program.pass_failed): the program keeps running with the error of that pass. A
    // lost Metal device (program.device_lost): the program waits to compile again on a new runtime.
    const bool failed = (ok && e.rec.error_code == caliper_codes::kProgramPassFailed) ||
                        (st == "waiting" && e.rec.error_code == caliper_codes::kProgramDeviceLost);
    if (const auto* diagnostic = new_failure ? last_failure : e.rec.item.find("error");
        diagnostic && (new_failure || (failed && e.rec.error_code != before_error)))
        changes_.push_back({e.rec.want.id, "failed", *diagnostic});
}

inline void ProgramSync::apply_item(const caliper_net::Json& item) {
    const std::string id = program_sync_detail::str_of(item, "id");
    Entry* e = find(id);
    if (!e) {
        if (std::find(removing_.begin(), removing_.end(), id) == removing_.end()) removing_.push_back(id);
        return;
    }
    if (!e->rec.want.refused_code.empty()) return;
    e->rec.item = item;
    e->rec.host = "script";
    // The script runs this source already (after a reconnect, say): it is
    // not sent again, so a stopped program stays stopped.
    if (program_sync_detail::str_of(item, "sha256") == e->rec.want.sha256) e->sent_sha = e->rec.want.sha256;
    e->rec.state = program_sync_detail::str_of(item, "state");
    if (e->rec.state.empty()) e->rec.state = "waiting";
    const caliper_net::Json* err = item.find("error");
    if (err && err->is_object()) {
        e->rec.error_code = program_sync_detail::str_of(*err, "code");
        e->rec.error_message = program_sync_detail::str_of(*err, "message");
        e->rec.line = program_sync_detail::u32_of(*err, "line");
        e->rec.column = program_sync_detail::u32_of(*err, "column");
    } else {
        e->rec.error_code.clear();
        e->rec.error_message.clear();
        e->rec.line = e->rec.column = 0;
    }
    const caliper_net::Json* warn = item.find("warning");
    if (warn && warn->is_object()) {
        e->rec.warning_code = program_sync_detail::str_of(*warn, "code");
        e->rec.warning_message = program_sync_detail::str_of(*warn, "message");
        e->rec.warning_line = program_sync_detail::u32_of(*warn, "line");
        e->rec.warning_column = program_sync_detail::u32_of(*warn, "column");
    } else {
        e->rec.warning_code.clear();
        e->rec.warning_message.clear();
        e->rec.warning_line = e->rec.warning_column = 0;
    }
    note_change(*e);
}

// A PROGRAM that the script or a hub refused. The error `limit` has two causes: the script has no place for one
// more program, or the queue of the hub is busy. A program that the script holds already needs no new place, and
// the script never refuses a removal or new values with this error. Those messages go out again. A new program has
// no place when the script holds as many wanted programs as it can.
inline void ProgramSync::apply_refusal(uint32_t request, const ProgramAnswer& a) {
    const bool limit = a.error_code == CALIPER_NET_ERR_LIMIT;
    if (const auto removal = removals_.find(request); removal != removals_.end()) {
        if (limit && !find(removal->second)) removing_.push_back(removal->second);
        removals_.erase(removal);
        return;
    }
    const auto held = std::count_if(entries_.begin(), entries_.end(),
                                    [](const Entry& e) { return e.rec.host == "script"; });
    for (Entry& e : entries_) {
        if (e.params_request == request) {
            e.params_request = 0;
            e.params_dirty = e.params_dirty || limit;
        }
        if (e.pending != request) continue;
        e.pending = 0;
        const bool installed = e.rec.host == "script";
        const bool full = limit && !installed && held >= CALIPER_NET_MAX_PROGRAMS;
        if (limit && !full && (installed || e.sends < kMaxSends)) {
            e.sent_sha.clear();
            if (installed) --e.sends;
            continue;
        }
        e.limit_refused = limit;
        e.rec.state = "refused";
        e.rec.error_code = full ? caliper_codes::kProgramOverLimits : caliper_codes::kProgramUnavailable;
        e.rec.error_message = "The stream refused the program (" + a.error_code + ")" +
                              (a.error_message.empty() ? std::string(".") : ": " + a.error_message);
        e.rec.line = e.rec.column = 0;
        e.rec.warning_code.clear();
        e.rec.warning_message.clear();
        e.rec.warning_line = e.rec.warning_column = 0;
        note_change(e);
    }
}

inline void ProgramSync::poll(ProgramLink& link) {
    const bool ready = link.ready();
    std::vector<ProgramAnswer> answers = link.take();
    std::lock_guard<std::mutex> g(mu_);
    if (!ready) {
        // No script takes programs: each wanted program waits, and is sent
        // again once one does.
        if (was_ready_) {
            for (Entry& e : entries_) {
                e.sent_sha.clear();
                e.sends = 0;
                e.pending = 0;
                if (!e.rec.want.refused_code.empty()) continue;
                e.rec.host = "none";
                e.rec.state = "waiting";
                e.rec.item = caliper_net::Json();
                e.rec.error_code.clear();
                e.rec.error_message.clear();
                e.rec.line = e.rec.column = 0;
                e.rec.warning_code.clear();
                e.rec.warning_message.clear();
                e.rec.warning_line = e.rec.warning_column = 0;
                e.seen.clear();
                e.seen_state.clear();
                e.seen_sha.clear();
                e.seen_warning.clear();
                e.seen_error.clear();
                e.seen_failed_passes = 0;
                e.seen_failure.clear();
            }
            removing_.clear();
            removals_.clear();
        }
        was_ready_ = false;
        return;
    }
    was_ready_ = true;
    const uint64_t epoch = link.epoch();
    if (epoch != epoch_) {
        epoch_ = epoch;
        removals_.clear();
        for (Entry& e : entries_) {
            e.sent_sha.clear();
            e.sends = 0;
            e.pending = 0;
        }
    }

    for (ProgramAnswer& a : answers) {
        if (!a.error_code.empty()) {
            if (a.request_id) apply_refusal(*a.request_id, a);
            continue;
        }
        if (!a.programs.is_array()) continue;
        if (a.request_id) removals_.erase(*a.request_id);
        std::vector<std::string> reported;
        for (const caliper_net::Json& item : a.programs.items()) {
            reported.push_back(program_sync_detail::str_of(item, "id"));
            apply_item(item);
        }
        for (Entry& e : entries_) {
            if (a.request_id && e.pending == *a.request_id) e.pending = 0;
            // A program the script no longer holds (it removed its programs
            // while no viewer watched) goes out again, a few times at most.
            const bool held = std::find(reported.begin(), reported.end(), e.rec.want.id) != reported.end();
            if (!held && e.pending == 0 && !e.sent_sha.empty() && e.rec.host == "script") {
                e.sent_sha.clear();
                e.rec.host = "none";
                e.rec.state = "waiting";
                e.rec.item = caliper_net::Json();
                e.rec.warning_code.clear();
                e.rec.warning_message.clear();
                e.rec.warning_line = e.rec.warning_column = 0;
            }
        }
    }

    // The removals go first, because a script takes a new program only when it has a place. A program that
    // found no place before goes out again after a removal.
    while (!removing_.empty()) {
        caliper_net::wire::Program m;
        m.op = CALIPER_NET_PROGRAM_REMOVE;
        m.id = removing_.front();
        const uint32_t rid = link.send(std::move(m));
        if (rid == 0) return;   // the queue is full: the next frame tries again
        removals_[rid] = removing_.front();
        removing_.erase(removing_.begin());
        for (Entry& e : entries_) {
            if (!e.limit_refused) continue;
            e.limit_refused = false;
            e.sent_sha.clear();
            e.sends = 0;
            e.rec.state = "waiting";
            e.rec.error_code.clear();
            e.rec.error_message.clear();
            note_change(e);
        }
    }
    for (Entry& e : entries_) {
        if (!e.rec.want.refused_code.empty() || e.sent_sha == e.rec.want.sha256) continue;
        if (e.sends >= kMaxSends) continue;
        const WantedProgram& w = e.rec.want;
        caliper_net::wire::Program m;
        m.op = CALIPER_NET_PROGRAM_SET;
        m.id = w.id;
        if (w.instance()) {
            // An instance goes only to a script that takes pieces; until then it shows why.
            if (!link.takes_pieces()) {
                if (e.rec.error_code != caliper_codes::kProgramResourcesUnavailable) {
                    e.rec.host = "none";
                    e.rec.state = "refused";
                    e.rec.item = caliper_net::Json();
                    e.rec.error_code = caliper_codes::kProgramResourcesUnavailable;
                    e.rec.error_message = "The attached script takes no pieces: it and the server must announce the "
                                          "capability resources, which " +
                                          std::string(caliper_names::kProductPythonTitle) +
                                          " does under caliper.watch(model, optimizer).";
                    e.rec.line = e.rec.column = 0;
                    e.rec.warning_code.clear();
                    e.rec.warning_message.clear();
                    e.rec.warning_line = e.rec.warning_column = 0;
                    note_change(e);
                }
                continue;
            }
            m.piece = w.piece;
            m.manifest = w.manifest;
            if (w.bind.is_object() && w.bind.size() > 0) m.bind = w.bind;
            if (w.params.is_object()) m.params = w.params;
            if (!w.panel.empty()) m.panel = w.panel;
            if (w.segments.is_array()) m.segments = w.segments;
            if (!w.common.empty()) m.common = w.common;
            if (!w.derive.empty()) m.derive = w.derive;
            if (!w.draw.empty()) m.draw = w.draw;
        } else {
            m.declaration = w.declaration;
            if (w.params.is_object()) m.declaration.set("params", w.params);
            m.wgsl = w.wgsl;
            m.sha256 = w.sha256;
            if (!w.scene.empty()) m.scene = w.scene;
        }
        const uint32_t rid = link.send(std::move(m));
        if (rid == 0) break;   // the queue is full: the next frame tries again
        e.pending = rid;
        e.sent_sha = e.rec.want.sha256;
        e.params_dirty = false;   // the set carries the values of now
        e.limit_refused = false;
        ++e.sends;
    }
    // New values of a program that the script holds: they apply at its next pass.
    for (Entry& e : entries_) {
        if (!e.params_dirty || e.sent_sha != e.rec.want.sha256 || !e.rec.want.params.is_object()) continue;
        caliper_net::wire::Program m;
        m.op = CALIPER_NET_PROGRAM_PARAMS;
        m.id = e.rec.want.id;
        m.params = e.rec.want.params;
        const uint32_t rid = link.send(std::move(m));
        if (rid == 0) break;
        e.params_request = rid;
        e.params_dirty = false;
    }
}

inline std::vector<ProgramRecord> ProgramSync::records() const {
    std::lock_guard<std::mutex> g(mu_);
    std::vector<ProgramRecord> out;
    out.reserve(entries_.size());
    for (const Entry& e : entries_) out.push_back(e.rec);
    return out;
}

inline std::set<std::string> ProgramSync::stopped_programs() const {
    std::lock_guard<std::mutex> g(mu_);
    std::set<std::string> ids;
    for (const Entry& e : entries_)
        if (e.rec.state == "stopped" || e.rec.state == "refused") ids.insert(e.rec.want.id);
    return ids;
}

inline std::vector<ProgramChange> ProgramSync::take_changes() {
    std::lock_guard<std::mutex> g(mu_);
    std::vector<ProgramChange> out;
    out.swap(changes_);
    return out;
}

}  // namespace caliper_live

#if defined(CALIPER_WITH_BUILDER) && CALIPER_WITH_BUILDER
// ---- the builder session's ProgramHost (the caliper executable only) --------------------------
#include <core/commands/sha256.h>
#include <core/operators/operators.h>
#include <compute/programs/pieces.h>
#include <compute/programs/sandbox.h>
#include <core/session/history.h>
#include <core/session/chain_hooks.h>
#include <core/session/piece_commands.h>
#include <core/session/program_host.h>
#include <core/session/session.h>
#include <core/session/values.h>
#include <core/blueprint/control.h>
#include <runtime/scene/path.h>
#include <compute/programs/program.h>

#include <nlohmann/json.hpp>

#include <cmath>
#include <functional>
#include <map>
#include <optional>

namespace caliper_live {

// The name in the script of a program or of its entity, where a different one has the name of the blueprint
// there: that name, a hyphen and 12 hex digits of the SHA-256 of the instrument and the name. A longer name loses
// its end at `max` bytes, and the digits still name the complete one. The same name of an instrument thus has the
// same second name each time. `end` is where the digits go.
inline std::string second_name(const std::string& instrument, const std::string& name, std::size_t end, std::size_t max) {
    const std::string pair = instrument + "\n" + name;
    const std::string tail = "-" + caliper_builder::command_sha256_hex(pair).substr(0, 12) + name.substr(end);
    return name.substr(0, std::min(end, max - tail.size())) + tail;
}
// An operator has the digits in its source: operator.<source>-<digits>.0.
inline std::string second_program_id(const std::string& instrument, const std::string& id) {
    return second_name(instrument, id, id.rfind("operator.", 0) == 0 ? id.rfind('.') : id.size(), CALIPER_NET_PROGRAM_ID_MAX);
}
inline std::string second_entity_path(const std::string& instrument, const std::string& path) {
    const std::size_t segment = path.rfind('/') + 1;   // 0 for a path of one segment
    return second_name(instrument, path, path.size(),
                       std::min<std::size_t>(CALIPER_NET_PATH_MAX, segment + caliper_scene::kMaxSegmentBytes));
}

// The names in the script that all instruments share: the IDs of the programs, or the entity paths of the
// programs in one scene. A program that did not change keeps its name, and an equal one shares it. An edited one
// keeps its name while no other one has it. A new one gets the name of its blueprint, or its second name when that
// one belongs to another program. A name belongs to the first program that ran under it, until forget().
class ScriptNames {
public:
    using Second = std::string (*)(const std::string& instrument, const std::string& name);
    struct Wanted {
        const caliper_builder::HostedInstrument* owner = nullptr;
        std::string name;                    // in the blueprint
        std::string identity;                // equal for two programs that are one program in the script
    };
    explicit ScriptNames(Second second) : second_(second) {}

    void update(const std::vector<Wanted>& wanted) {
        std::map<std::pair<std::string, std::string>, std::string> shared;   // by name in the blueprint and identity
        std::set<std::string> taken;
        std::map<std::pair<std::string, std::string>, Use> uses;
        for (const Wanted& w : wanted) {
            const auto old = uses_.find({w.owner->part, w.name});
            if (old == uses_.end() || old->second.identity != w.identity) continue;
            if (shared.emplace(std::pair(w.name, w.identity), old->second.name).second) taken.insert(old->second.name);
        }
        const auto free = [&](const Wanted& w, const std::string& name) {
            const auto owner = owners_.find(name);
            return !taken.count(name) && (owner == owners_.end() || owner->second.first == w.owner->part ||
                                          owner->second.second == w.identity);
        };
        for (const Wanted& w : wanted) {
            auto same = shared.find({w.name, w.identity});
            if (same == shared.end()) {
                const auto old = uses_.find({w.owner->part, w.name});
                std::string name = old != uses_.end() && free(w, old->second.name) ? old->second.name : w.name;
                while (!free(w, name)) name = second_(w.owner->instrument, name);
                same = shared.emplace(std::pair(w.name, w.identity), name).first;
                taken.insert(name);
            }
            uses[{w.owner->part, w.name}] = {same->second, w.identity};
            const auto [owner, added] = owners_.emplace(same->second, std::pair(w.owner->part, w.identity));
            if (!added && owner->second.first == w.owner->part) owner->second.second = w.identity;
        }
        uses_ = std::move(uses);
    }
    // The name in the script of a name in the blueprint, or null when the instrument has none.
    const std::string* find(const std::string& part, const std::string& name) const {
        const auto use = uses_.find({part, name});
        return use == uses_.end() ? nullptr : &use->second.name;
    }
    void forget() { owners_.clear(); }

private:
    struct Use {
        std::string name, identity;
    };
    Second second_;
    std::map<std::pair<std::string, std::string>, Use> uses_;            // by part and name in the blueprint
    std::map<std::string, std::pair<std::string, std::string>> owners_;  // by name in the script: the first part and its identity
};

class AppProgramHost final : public caliper_builder::ProgramHost {
public:
    // The programs of the shown instruments, each with its declaration, its target scene and
    // its hash, and the program of each operator that runs in the script
    // (design/instrument-interface.md, Operator Programs). The next pump()
    // sends what differs. Frame thread.
    caliper_builder::ShownPrograms show(std::vector<caliper_builder::HostedInstrument> shown) override {
        // An empty list ends the project, and the next one starts with all IDs.
        if (shown.empty()) {
            ids_.forget();
            paths_.clear();
        }
        const std::string window = shown.empty() ? std::string() : shown.front().part;
        // An instrument keeps its place while a window shows it. The first ones get the places in the script.
        const auto place = [this](const caliper_builder::HostedInstrument& h) {
            return std::find_if(instruments_.begin(), instruments_.end(), [&](const auto& old) { return old.part == h.part; });
        };
        std::stable_sort(shown.begin(), shown.end(), [&](const auto& a, const auto& b) { return place(a) < place(b); });
        instruments_ = std::move(shown);
        find_operators();
        {
            std::lock_guard<std::mutex> lock(placed_mutex_);
            window_ = window;
        }
        rebuild();
        caliper_builder::ShownPrograms out;
        for (const auto& mine : instruments_) {
            caliper_builder::ScriptPrograms& programs = out[mine.instrument];
            const std::vector<Placed>& own = placed_.at(mine.part);
            for (const auto& other : instruments_)
                for (const Placed& p : placed_.at(other.part)) {
                    if (other.part == mine.part) {
                        if (p.id != p.script_id) programs.ids[p.id] = p.script_id;
                        if (p.entity != p.script_entity) programs.entities[p.scene][p.script_entity] = p.entity;
                    } else if (!p.entity.empty() &&
                               std::none_of(own.begin(), own.end(), [&](const Placed& o) { return o.script_id == p.script_id; })) {
                        programs.entities[p.scene][p.script_entity] = std::string();
                    }
                }
        }
        return out;
    }

    // Companion instruments share one live capture. Their compute programs
    // stay installed before and after the person opens each view.
    void set_capture_blueprint(const caliper_builder::blueprint::Blueprint& blueprint) {
        capture_ = {kCapturePart, std::string(), blueprint, nullptr};
        find_operators();
        rebuild();
    }

    // How many values of a reference the declared range of their param refused.
    std::uint64_t refused_params() const { return refused_params_; }

    // Where the pieces of the library and the workspace come from: the piece
    // that a pin names, or nothing when its source lacks it. An inline piece
    // comes from the open blueprint. Without a lookup, a program pinned to a
    // library or workspace piece is refused with piece.missing. Frame thread.
    using PieceLookup =
        std::function<std::optional<caliper_builder::blueprint::Piece>(const caliper_builder::blueprint::PieceRef&)>;
    void set_pieces(PieceLookup lookup) {
        pieces_ = std::move(lookup);
        rebuild();
    }

    // Retains each RESOURCE version in `history`, with
    // the `keep` and the element's fields of its resource in the piece of its
    // program. Only a resource that the pinned piece publishes is kept, with
    // the declared stride (4 for a texel) and size, at most the declared
    // count, and count * stride bytes; another version is refused and
    // counted, thus a producer cannot make the history keep names or bytes
    // that no piece declared. The history keeps only the versions of the
    // open blueprint's instances.
    // The declarations are immutable on the receive thread. A new blueprint
    // replaces this callback before the host sends its program updates.
    std::function<void(const ReceivedResource&)> resource_retainer(caliper_builder::StepHistory& history) const {
        return [this, info = resource_info_, &history](const ReceivedResource& r) {
            ++resources_received_;
            const auto p = info.find(r.program);
            if (p == info.end() || !p->second.count(r.resource) || !declared(p->second.at(r.resource), r)) {
                ++resources_refused_;
                return;
            }
            const auto q = p->second.find(r.resource);
            caliper_builder::ResourceVersion v;
            v.step = r.step;
            v.count = r.count;
            v.stride = r.stride;
            v.width = r.width;
            v.height = r.height;
            v.format = r.format;
            v.elements = r.elements;
            v.bytes = r.bytes;
            history.append_resource(r.program, r.resource, q->second.keep, q->second.fields, std::move(v));
        };
    }

    void deliver_resources(ProgramLink& link, caliper_builder::StepHistory& history) {
        const auto retain = resource_retainer(history);
        for (const ReceivedResource& r : link.take_resources()) retain(r);
    }
    // The RESOURCE versions received so far, and those of them that no
    // published resource of the program's piece declares.
    std::uint64_t resources_received() const { return resources_received_; }
    std::uint64_t resources_refused() const { return resources_refused_; }

    std::set<std::string> stopped_programs() const { return sync_.stopped_programs(); }

    std::vector<caliper_builder::ProgramStatus> status(const std::string& part) const override {
        const std::vector<ProgramRecord> records = sync_.records();
        std::lock_guard<std::mutex> lock(placed_mutex_);
        std::vector<caliper_builder::ProgramStatus> out;
        if (const auto own = placed_.find(part); own != placed_.end())
            for (const Placed& p : own->second)
                for (const ProgramRecord& r : records)
                    if (r.want.id == p.script_id) out.push_back(status_of(r, p));
        return out;
    }
    std::vector<caliper_builder::ProgramStatus> status() const override {
        std::string window;
        {
            std::lock_guard<std::mutex> lock(placed_mutex_);
            window = window_;
        }
        return status(window);
    }

    // What a reference reads now (ValueStore::value() in the app).
    using Evaluate = std::function<nlohmann::json(const caliper_builder::blueprint::Reference&)>;

    // Evaluates the references of each program's params with the values of its
    // instrument, or with `evaluate` when it has none, and,
    // when `resolver` is given, asks it for the shape of each operator's
    // input. A changed value goes out at the next pump() as PROGRAM op params
    // (applied at the next pass, with no new hash), and a changed shape sends
    // the operator again. Returns whether anything changed. Frame thread.
    bool refresh(const Evaluate& evaluate, const caliper_builder::blueprint::SourceResolver* resolver) {
        bool changed = false;
        for (auto& [id, params] : params_) {
            (void)id;
            if (!params.values && !evaluate) continue;
            for (auto& [name, slot] : params.slots) {
                (void)name;
                if (!caliper_builder::blueprint::is_reference(slot.place)) continue;
                const auto& reference = std::get<caliper_builder::blueprint::Reference>(slot.place);
                const nlohmann::json v = params.values ? params.values->value(reference) : evaluate(reference);
                if (!v.is_number() || !std::isfinite(v.get<double>()) || v.get<double>() == slot.value) continue;
                // A value outside the declared range of the field in
                // struct Params is refused: the program keeps the last
                // value it took, and nothing goes to the script.
                if (slot.type && !caliper_builder::programs::param_in_range(*slot.type, v.get<double>())) {
                    ++refused_params_;
                    continue;
                }
                slot.value = v.get<double>();
                changed = true;
            }
        }
        if (resolver && *resolver)
            for (Operator& op : operators_) {
                std::vector<std::int64_t> shape;
                if (op.source.catalog)
                    if (auto r = (*resolver)(*op.source.catalog))
                        if (r->shape) shape = *r->shape;
                if (shape != op.shape) {
                    op.shape = std::move(shape);
                    changed = true;
                }
            }
        if (changed) rebuild();
        return changed;
    }

    // Once per frame with the open session: refresh(), with the session's
    // catalog every kShapeFrames frames, then the sync and the program events.
    // Frame thread.
    void pump(ProgramLink& link, caliper_builder::Session* session) {
        if (session) {
            if (!operators_.empty() && frames_++ % kShapeFrames == 0) {
                const caliper_builder::blueprint::SourceResolver resolver = session->source_resolver();
                refresh(nullptr, &resolver);
            } else if (!params_.empty()) {
                refresh(nullptr, nullptr);
            }
        }
        pump(link, session ? &session->events() : nullptr);
        if (session) deliver_resources(link, session->history());
    }

    // Once per frame: runs the sync through `link` and pushes one `program`
    // event for each change into `sink` (none when null). Frame thread.
    void pump(ProgramLink& link, caliper_builder::EventSink* sink) {
        sync_.poll(link);
        std::vector<ProgramChange> changes = sync_.take_changes();
        if (!sink || changes.empty()) return;
        const std::vector<ProgramRecord> recs = sync_.records();
        const auto push = [&](const ProgramChange& c, caliper_builder::ProgramStatus status, const std::string& instrument) {
            if (c.failure.is_object()) status.error = program_error(&c.failure);
            caliper_builder::push_program_event(*sink, status, c.change, instrument);
        };
        for (const ProgramChange& c : changes)
            for (const ProgramRecord& r : recs) {
                if (r.want.id != c.id) continue;
                bool shown = false;
                for (const auto& instrument : instruments_)
                    for (const Placed& p : placed_.at(instrument.part)) {
                        if (p.script_id != c.id) continue;
                        shown = true;
                        const bool saved = instrument.instrument.rfind('#', 0) != 0;
                        push(c, status_of(r, p), saved ? instrument.instrument : std::string());
                    }
                if (!shown) push(c, to_status(r), {});
            }
    }

    // The wanted program of `p`: its declaration without the source, the
    // scene of a geometry output's panel, the SHA-256 of the source, and its
    // params with `values` in place of the references (each reference's
    // default, else 0, when `values` has none).
    static WantedProgram wanted_program(const caliper_builder::blueprint::Blueprint& blueprint,
                                        const caliper_builder::blueprint::Program& p,
                                        const std::map<std::string, double>* values = nullptr) {
        namespace sp = caliper_builder::blueprint;
        WantedProgram w;
        w.id = p.id;
        w.wgsl = p.wgsl;
        w.sha256 = caliper_builder::command_sha256_hex(p.wgsl);
        const bool geometry = p.output.kind == sp::OutputKind::geometry;
        const bool tensor = p.output.kind == sp::OutputKind::tensor;
        w.kind = p.builtin ? "operator" : sp::output_kind_name(p.output.kind);
        nlohmann::json out = {{"kind", sp::output_kind_name(p.output.kind)}};
        if (geometry) {
            w.panel = p.output.panel;
            for (const auto& panel : blueprint.panels) {
                if (panel.id != p.output.panel || panel.primitive != sp::Primitive::scene) continue;
                auto it = panel.bind.find(sp::kSceneSlot);
                if (it != panel.bind.end() && !it->second.bindings.empty())
                    if (auto name = sp::live_scene_name(it->second.bindings.front())) w.scene = *name;
            }
            out["panel"] = p.output.panel;
            out["entity"] = p.output.entity.value_or("programs/" + p.id);
            out["part"] = p.output.part == sp::GeometryPart::lines ? "lines" : "points";
            out["max_count"] = p.output.max_count;
            nlohmann::json arrays = nlohmann::json::array();
            for (sp::GeometryArray a : p.output.arrays)
                arrays.push_back(a == sp::GeometryArray::positions ? "positions"
                                 : a == sp::GeometryArray::colors  ? "colors"
                                 : a == sp::GeometryArray::values  ? "values"
                                                                   : "radii");
            out["arrays"] = arrays;
            nlohmann::json style = nlohmann::json::object();
            if (p.output.style.colormap) style["colormap"] = *p.output.style.colormap;
            if (p.output.style.vmin) style["vmin"] = *p.output.style.vmin;
            if (p.output.style.vmax) style["vmax"] = *p.output.style.vmax;
            if (!style.empty()) out["style"] = style;
        } else if (tensor) {
            out["shape"] = p.output.shape;
        } else {
            out["width"] = p.output.width;
            out["height"] = p.output.height;
            out["format"] = "rgba8unorm";
        }
        nlohmann::json d = {{"output", out}};
        if (p.title) d["title"] = *p.title;
        if (p.entry) d["entry"] = *p.entry;
        nlohmann::json inputs = nlohmann::json::array();
        for (const auto& in : p.inputs) inputs.push_back({{"var", in.var}, {"source", in.source}});
        d["inputs"] = inputs;
        nlohmann::json limits = nlohmann::json::object();
        if (p.limits.time_ms) limits["time_ms"] = *p.limits.time_ms;
        if (p.limits.memory_mb) limits["memory_mb"] = *p.limits.memory_mb;
        if (p.limits.every) limits["every"] = *p.limits.every;
        if (!limits.empty()) d["limits"] = limits;
        if (p.workgroups) d["workgroups"] = *p.workgroups;
        if (p.builtin) d["builtin"] = *p.builtin;
        const std::string text = d.dump();
        std::string err;
        caliper_net::Json::parse(text.data(), text.size(), &w.declaration, &err);
        if (!p.params.empty()) {
            nlohmann::json params = nlohmann::json::object();
            for (const auto& [name, place] : p.params) {
                double v = 0;
                if (!sp::is_reference(place)) {
                    v = std::get<double>(place);
                } else if (values && values->count(name)) {
                    v = values->at(name);
                } else {
                    const nlohmann::json& fallback = std::get<sp::Reference>(place).fallback;
                    if (fallback.is_number()) v = fallback.get<double>();
                }
                params[name] = v;
            }
            const std::string ptext = params.dump();
            caliper_net::Json::parse(ptext.data(), ptext.size(), &w.params, &err);
        }
        if (p.id.size() > CALIPER_NET_PROGRAM_ID_MAX) {
            w.refused_code = caliper_codes::kProgramBadTarget;
            w.refused_message = "A program id is at most " + std::to_string(CALIPER_NET_PROGRAM_ID_MAX) +
                                " bytes on the wire, so that its view program.<id> fits a view name" +
                                (p.builtin ? "; give the operator's source a shorter id." : ".");
        } else if (geometry && w.scene.empty()) {
            w.refused_code = caliper_codes::kProgramBadTarget;
            w.refused_message = "The panel " + p.output.panel + " is not a scene panel bound to a live scene.";
        }
        return w;
    }

    // The wanted program of an instance of a piece: the pin, the manifest as
    // canonical JSON, the bindings, the params with `values` in place of the
    // references, the panel, and the sections with the imports resolved:
    // `common` holds the lib modules and common.wgsl, and `segments` their
    // lines. A missing piece, another hash than the pin's, or imports that do
    // not resolve refuse it before anything goes out.
    static WantedProgram wanted_instance(const caliper_builder::blueprint::Program& p,
                                         const caliper_builder::blueprint::Piece* piece,
                                         const std::map<std::string, double>& values) {
        namespace sp = caliper_builder::blueprint;
        namespace pg = caliper_builder::programs;
        WantedProgram w;
        w.id = p.id;
        w.kind = "piece";
        w.panel = p.panel.value_or("");
        const sp::PieceRef& ref = *p.piece;
        const std::string hex_prefix = "sha256:";
        w.sha256 = ref.hash.compare(0, hex_prefix.size(), hex_prefix) == 0 ? ref.hash.substr(hex_prefix.size()) : ref.hash;
        w.piece = caliper_net::Json::object();
        w.piece.set("name", ref.name);
        w.piece.set("version", ref.version);
        w.piece.set("hash", ref.hash);
        w.piece.set("from", sp::piece_from_name(ref.from));
        auto refuse = [&](const std::string& code, const std::string& message) {
            w.refused_code = code;
            w.refused_message = message;
            return w;
        };
        const std::string pin = ref.name + "@" + std::to_string(ref.version);
        if (p.id.size() > CALIPER_NET_PROGRAM_ID_MAX)
            return refuse(caliper_codes::kProgramBadTarget,
                          "A program id is at most " + std::to_string(CALIPER_NET_PROGRAM_ID_MAX) + " bytes on the wire.");
        // A pin needs its hash, which the editor writes only into the pins of
        // its commands: a pin of a blueprint file without one is a missing key.
        if (ref.hash.empty())
            return refuse(caliper_codes::kBlueprintMissingKey, caliper_builder::pin_without_hash_message(ref));
        if (!piece)
            return refuse(pg::kPieceMissing, "The piece " + pin + " that the program " + p.id + " pins is not in " +
                                                 sp::piece_from_name(ref.from) + ".");
        // The app's check of the hash is the one that counts: the script gets
        // the resolved text without the author's files, thus it checks only the
        // hash's form. The hash is computed here from the text that goes out,
        // never taken from the piece's own `hash`, which an inline piece states.
        const std::string hash = pg::piece_hash(*piece);
        if (hash != ref.hash)
            return refuse(pg::kPieceHashMismatch, "The piece " + pin + " has the hash " + hash +
                                                      ", and the program " + p.id + " pins " + ref.hash + ".");
        const pg::Resolved resolved = pg::resolve_imports(*piece);
        if (!resolved.verdict.ok()) return refuse(resolved.verdict.code, resolved.verdict.message);
        auto file = [&](const char* name) {
            auto it = resolved.files.find(name);
            return it == resolved.files.end() ? std::string() : it->second;
        };
        auto lines = [](const std::string& t) {
            std::uint32_t n = (std::uint32_t)std::count(t.begin(), t.end(), '\n');
            return t.empty() || t.back() == '\n' ? n : n + 1;
        };
        const std::string common_file = file("common.wgsl");
        w.common = resolved.lib_text + common_file;
        w.segments = caliper_net::Json::array();
        for (const pg::Segment& seg : resolved.lib_segments) {
            caliper_net::Json j = caliper_net::Json::object();
            j.set("part", seg.part);
            j.set("first_line", seg.first_line);
            j.set("lines", seg.lines);
            w.segments.push(std::move(j));
        }
        if (!common_file.empty()) {
            caliper_net::Json j = caliper_net::Json::object();
            j.set("part", "common.wgsl");
            j.set("first_line", lines(resolved.lib_text) + 1);
            j.set("lines", lines(common_file));
            w.segments.push(std::move(j));
        }
        if (piece->derive) w.derive = file("derive.wgsl");
        if (piece->draw) w.draw = file("draw.wgsl");
        if (w.derive.empty() && w.draw.empty())
            return refuse(pg::kPieceBadManifest, "The piece " + pin + " has neither a derive half nor a draw half.");
        std::string err;
        const std::string manifest = pg::canonical_manifest(*piece);
        if (manifest.empty() || !caliper_net::Json::parse(manifest.data(), manifest.size(), &w.manifest, &err))
            return refuse(pg::kProgramNotBuilt, "The manifest of the piece " + pin + " has no canonical form yet.");
        w.bind = caliper_net::Json::object();
        for (const auto& [input, binding] : p.bind) w.bind.set(input, binding);
        if (!values.empty()) {
            w.params = caliper_net::Json::object();
            for (const auto& [name, v] : values) w.params.set(name, v);
        }
        return w;
    }

    static std::optional<caliper_builder::ProgramError> program_error(const caliper_net::Json* value) {
        using namespace program_sync_detail;
        if (!value || !value->is_object()) return std::nullopt;
        std::uint64_t count = 0;
        const auto* occurrence = value->find("occurrence");
        const bool has_occurrence = occurrence && occurrence->get_u64(&count);
        return caliper_builder::ProgramError{str_of(*value, "code"), str_of(*value, "message"),
                                             u32_of(*value, "line"), u32_of(*value, "column"),
                                             has_occurrence ? std::optional(count) : std::nullopt};
    }

    // The status item of program.status of `r`.
    static caliper_builder::ProgramStatus to_status(const ProgramRecord& r) {
        caliper_builder::ProgramStatus s;
        s.id = r.want.id;
        s.kind = r.want.kind;
        s.host = r.host;
        s.state = r.state;
        s.panel = r.want.panel;
        const caliper_net::Json& it = r.item;
        auto u32 = [&](const char* k) -> std::optional<std::uint32_t> {
            uint64_t v = 0;
            const caliper_net::Json* j = it.is_object() ? it.find(k) : nullptr;
            if (j && j->get_u64(&v) && v <= 0xffffffffull) return static_cast<std::uint32_t>(v);
            return std::nullopt;
        };
        auto u64 = [&](const char* k) -> std::uint64_t {
            uint64_t v = 0;
            const caliper_net::Json* j = it.is_object() ? it.find(k) : nullptr;
            return j && j->get_u64(&v) ? v : 0;
        };
        auto num = [&](const char* k) -> std::optional<double> {
            const caliper_net::Json* j = it.is_object() ? it.find(k) : nullptr;
            if (j && j->is_number()) return j->as_double();
            return std::nullopt;
        };
        s.every = u32("every");
        s.every_min = u32("every_min");
        s.last_pass_ms = num("last_pass_ms");
        s.median_pass_ms = num("median_pass_ms");
        s.last_cost_ms = num("last_cost_ms");
        s.step_ms = num("step_ms");
        s.overhead_share = num("overhead_share");
        s.passes_per_s = num("passes_per_s");
        if (const caliper_net::Json* j = it.is_object() ? it.find("last_step") : nullptr) {
            int64_t v = 0;
            if (j->get_i64(&v)) s.last_step = v;
        }
        s.runs = u64("runs");
        s.failed_passes = u64("failed_passes");
        s.last_failure = program_error(it.find("last_failure"));
        s.memory_bytes = u64("memory_bytes");
        s.memory_limit_bytes = u64("memory_limit_bytes");
        if (const caliper_net::Json* j = it.is_object() ? it.find("sha256") : nullptr)
            if (j->is_string() && !j->as_string().empty()) s.sha256 = j->as_string();
        if (!r.error_code.empty())
            s.error = caliper_builder::ProgramError{r.error_code, r.error_message, r.line, r.column};
        if (!r.warning_code.empty())
            s.warning =
                caliper_builder::ProgramError{r.warning_code, r.warning_message, r.warning_line, r.warning_column};
        // The script runs an instance's derive half; its events name that half.
        if (r.want.kind == "piece" && !r.want.derive.empty()) s.half = "derive";
        return s;
    }

    // The catalog id of the root of `source`'s chain: its own catalog, or the
    // catalog of the first source up its `from` links that has one.
    static std::optional<std::string> root_catalog(const caliper_builder::blueprint::Blueprint& blueprint,
                                                   const caliper_builder::blueprint::Source& source) {
        const caliper_builder::blueprint::Source* s = &source;
        for (std::size_t depth = 0; s && depth <= blueprint.sources.size(); ++depth) {
            if (s->catalog) return s->catalog;
            if (!s->from) return std::nullopt;
            const caliper_builder::blueprint::Source* up = nullptr;
            for (const auto& c : blueprint.sources)
                if (c.id == *s->from) up = &c;
            s = up;
        }
        return std::nullopt;
    }

private:
    // The frames between two reads of the operators' input shapes.
    static constexpr std::uint64_t kShapeFrames = 30;

    // An operator that runs in the script: its source with the root's
    // catalog, and the input shape the catalog gave last (empty before).
    struct Operator {
        std::string part;                    // the instrument that has it
        caliper_builder::blueprint::Source source;
        std::vector<std::int64_t> shape;
    };
    // One param of a program: its place in the blueprint, its value now, and its
    // type in the program's struct Params when the WGSL declares it.
    struct ParamSlot {
        caliper_builder::blueprint::ValueOr<double> place;
        double value = 0;
        std::optional<caliper_builder::programs::ParamType> type;
    };

    // The params of a program with the values of its instrument.
    struct ProgramParams {
        std::shared_ptr<const caliper_builder::ValueStore> values;
        std::map<std::string, ParamSlot> slots;
    };

    // The keep, the element's fields and the declared form of one published resource.
    struct ResourceInfo {
        std::uint32_t keep = 0;
        std::vector<caliper_builder::ResourceField> fields;
        bool texture = false;
        std::uint32_t stride = 0;            // a buffer's element; 4 for a texel or a word of narrow elements
        std::uint32_t count = 0;             // a buffer's elements; a texture's most texels
        std::uint32_t width = 0, height = 0; // a texture's largest sides
        std::string format;                  // a texture's format as RESOURCE names it: empty for rgba8unorm
        std::uint32_t per_word = 1;          // a buffer's narrow elements in a word
    };

    // Whether a received version has the form that its resource declares: a texture's format and a size
    // within its largest sides and texels, with the words of those texels; a buffer at most its count,
    // narrow elements with their count and its words. Each side is checked before the product.
    static bool declared(const ResourceInfo& info, const ReceivedResource& r) {
        if (info.stride == 0 || r.stride != info.stride || !r.bytes) return false;
        if (info.texture) {
            if (r.elements) return false;
            // A version without texels carries no size and thus no format (RESOURCE has a format only with a size).
            if (r.count == 0) return r.width == 0 && r.height == 0 && r.format.empty() && r.bytes->empty();
            if (r.format != info.format) return false;
            if (r.width < 1 || r.width > info.width || r.height < 1 || r.height > info.height) return false;
            const std::uint64_t texels = std::uint64_t(r.width) * r.height;
            if (texels > info.count ||
                r.count != caliper_builder::blueprint::texture_words(info.format.empty() ? "rgba8unorm" : info.format, texels))
                return false;
        } else {
            if (r.width != 0 || r.height != 0 || !r.format.empty()) return false;
            if ((info.per_word > 1) != r.elements.has_value()) return false;
            if (r.elements ? (*r.elements > info.count ||
                              r.count != (std::uint64_t(*r.elements) + info.per_word - 1) / info.per_word)
                           : r.count > info.count)
                return false;
        }
        return r.bytes->size() == std::uint64_t(r.count) * r.stride;
    }

    // The piece that `ref` pins: an inline piece of its blueprint, or one of
    // the lookup's.
    std::optional<caliper_builder::blueprint::Piece> find_piece(const caliper_builder::blueprint::Blueprint& blueprint,
                                                                const caliper_builder::blueprint::PieceRef& ref) const {
        if (ref.from == caliper_builder::blueprint::PieceFrom::inline_piece) {
            for (const auto& piece : blueprint.pieces)
                if (piece.name == ref.name && piece.version == ref.version) return piece;
            return std::nullopt;
        }
        return pieces_ ? pieces_(ref) : std::nullopt;
    }

    // The keep and fields of each published resource of `piece`, for the history.
    static std::map<std::string, ResourceInfo> resource_infos(const caliper_builder::blueprint::Piece& piece) {
        namespace sp = caliper_builder::blueprint;
        std::map<std::string, ResourceInfo> out;
        for (const sp::Resource& r : piece.resources) {
            if (!r.publish) continue;
            ResourceInfo info;
            info.keep = r.keep.value_or(0);
            if (r.kind == sp::ResourceKind::texture) {
                info.fields.push_back({"texel", "u32", 0});
                info.texture = true;
                info.stride = 4;
                info.width = r.width;
                info.height = r.height;
                info.count = std::uint32_t(sp::texture_texels(r));   // at most 8,192 * 8,192
                info.format = sp::texture_format(r) == "rgba8unorm" ? std::string() : sp::texture_format(r);
            } else {
                caliper_builder::programs::ElementLayout layout;
                if (caliper_builder::programs::element_layout(r.layout, &layout).ok()) {
                    for (const auto& f : layout.fields) info.fields.push_back({f.name, f.type, f.offset});
                    info.stride = layout.stride;
                    info.count = r.count;
                    info.per_word = layout.per_word;
                }
            }
            out[r.id] = std::move(info);
        }
        return out;
    }

    // A program that an instrument asks for.
    struct Candidate {
        const caliper_builder::HostedInstrument* owner = nullptr;
        std::string id;                      // in the blueprint
        std::string panel, scene, entity;    // of a geometry output
        std::string message;                 // what the script would get, see set_identities()
        bool reads_values = false;           // a param or a step reads a control, a state or the selection
        std::string identity;                // set_identities()
        std::optional<WantedProgram> want;   // none for an operator before the catalog gives the shape of its input
        ProgramParams params;
        std::map<std::string, ResourceInfo> resources;
    };

    void find_operators() {
        const std::vector<Operator> before = std::exchange(operators_, {});
        const auto add = [&](const caliper_builder::HostedInstrument& instrument) {
            for (const auto& source : instrument.blueprint.sources) {
                if (!caliper_builder::operator_runs_in_script(instrument.blueprint, source, 0)) continue;
                Operator op{instrument.part, source, {}};
                op.source.catalog = root_catalog(instrument.blueprint, source);
                for (const Operator& old : before)
                    if (old.source == op.source) op.shape = old.shape;
                operators_.push_back(std::move(op));
            }
        };
        for (const auto& instrument : instruments_) add(instrument);
        add(capture_);
    }

    // The programs of one instrument with the params' values.
    void add_programs(const caliper_builder::HostedInstrument& instrument, std::vector<Candidate>* out) const {
        namespace sp = caliper_builder::blueprint;
        const sp::Blueprint& blueprint = instrument.blueprint;
        const std::size_t first = out->size();
        for (const auto& p : blueprint.programs) {
            Candidate c;
            c.owner = &instrument;
            c.id = p.id;
            c.params.values = instrument.values;
            std::map<std::string, double> values;
            std::vector<caliper_builder::programs::ParamField> fields;
            std::optional<sp::Piece> piece;
            if (p.piece) {
                piece = find_piece(blueprint, *p.piece);
                if (piece) {
                    const auto ui_file = piece->files.find("ui.luau");
                    // The panel host runs UI-only pieces. This host sends only GPU work to the script.
                    if (piece->ui && !piece->derive && !piece->draw &&
                        ui_file != piece->files.end() && !ui_file->second.empty())
                        continue;
                    c.resources = resource_infos(*piece);
                    for (const sp::PieceParam& pp : piece->params)
                        fields.push_back({pp.name, static_cast<caliper_builder::programs::ParamType>(pp.type)});
                }
            } else {
                caliper_builder::programs::params_fields(p.wgsl, &fields, nullptr);
            }
            const std::string* const id = ids_.find(instrument.part, p.id);
            const auto old = id ? params_.find(*id) : params_.end();
            for (const auto& [param, place] : p.params) {
                ParamSlot slot{place, 0, std::nullopt};
                for (const auto& f : fields)
                    if (f.name == param) slot.type = f.type;
                if (!sp::is_reference(place)) {
                    slot.value = std::get<double>(place);
                } else if (old != params_.end() && old->second.slots.count(param)) {
                    slot.value = old->second.slots.at(param).value;   // the last evaluated value
                } else if (const auto& d = std::get<sp::Reference>(place).fallback;
                           d.is_number() && (!slot.type || caliper_builder::programs::param_in_range(*slot.type, d.get<double>()))) {
                    slot.value = d.get<double>();
                }
                c.reads_values = c.reads_values || sp::is_reference(place);
                values[param] = slot.value;
                c.params.slots[param] = slot;
            }
            WantedProgram w = p.piece ? wanted_instance(p, piece ? &*piece : nullptr, values)
                                      : wanted_program(blueprint, p, &values);
            // A program of a foreign blueprint runs only after a review of its hash: the source's
            // SHA-256 for the one-pass form, the 64 hex digits of the piece's hash for an
            // instance, whatever the piece's source. wanted_instance() has checked that hash
            // against the piece's text already, thus the reviewed hash is the text that would go out.
            if (w.refused_code.empty() && blueprint.provenance.foreign) {
                const caliper_builder::programs::Verdict v =
                    caliper_builder::programs::check_provenance(blueprint.provenance, sp::program_target(p), w.sha256);
                if (!v.ok()) {
                    w.refused_code = kNeedsReview;
                    w.refused_message = v.message;
                }
            }
            c.panel = w.panel;
            c.scene = w.scene;
            if (!w.scene.empty()) c.entity = entity_of(w);
            c.message = message_of(w);
            for (const auto& [param, slot] : c.params.slots)
                if (!sp::is_reference(slot.place)) c.message += param + "=" + caliper_net::format_double(slot.value) + "\n";
            c.want = std::move(w);
            out->push_back(std::move(c));
        }
        for (const Operator& op : operators_) {
            if (op.part != instrument.part) continue;
            Candidate c;
            c.owner = &instrument;
            c.id = "operator." + op.source.id + ".0";
            // The input and the step decide the message, also before the shape is known.
            c.message = op.source.catalog.value_or(std::string()) + "\n" +
                        sp::to_json(op.source).value("transform", nlohmann::json::array()).at(0).dump();
            c.reads_values = !op.source.transforms[0].references.empty();
            // Before the catalog gives the input's shape, the operator waits
            // and program.status reports it with host none.
            if (!op.shape.empty()) {
                const sp::Program p = caliper_builder::operators::operator_program(op.source, 0, op.shape);
                c.want = wanted_program(blueprint, p);
                if (p.output.shape.empty()) {
                    c.want->refused_code = caliper_codes::kBlueprintOperatorShape;
                    c.want->refused_message = "The operator " + std::string(sp::to_string(op.source.transforms[0].op)) +
                                              " takes a tensor of rank 2, and " + op.source.catalog.value_or("its input") +
                                              " has rank " + std::to_string(op.shape.size()) + ".";
                }
            }
            out->push_back(std::move(c));
        }
        set_identities(out->begin() + static_cast<std::ptrdiff_t>(first), out->end());
    }

    // The message of a program without the two texts that change nothing in the script: the title and the name of
    // the panel. The hash of a piece stands for its manifest and its files.
    static std::string message_of(const WantedProgram& w) {
        caliper_net::Json declaration = w.declaration;
        declaration.erase("title");
        if (const caliper_net::Json* output = declaration.find("output")) {
            caliper_net::Json kept = *output;
            kept.erase("panel");
            declaration.set("output", std::move(kept));
        }
        std::string out;
        for (const std::string& part : {w.kind, w.scene, w.sha256, declaration.dump(), w.piece.dump(), w.bind.dump(), w.refused_code})
            out += part + "\n";
        return out;
    }

    // What decides whether instruments share a program: they do when it has the same identity in each. That is the
    // case when the script would get the same message from each, and nothing that the program computes from reads a
    // control, a state or the selection, because each instrument has its own values. A program also computes from the
    // programs whose resources it binds, thus their messages count too. [first, last) are the programs of one instrument.
    template <class It>
    static void set_identities(It first, It last) {
        for (It c = first; c != last; ++c) {
            std::vector<const Candidate*> all{&*c};
            bool reads_values = false;
            std::string messages;
            for (std::size_t i = 0; i < all.size(); ++i) {
                reads_values = reads_values || all[i]->reads_values;
                messages += all[i]->message + "\n";
                if (!all[i]->want) continue;
                for (const auto& [input, target] : all[i]->want->bind.members())
                    for (It other = first; other != last; ++other)
                        if (other->id == bound_program(target.as_string()) &&
                            std::find(all.begin(), all.end(), &*other) == all.end())
                            all.push_back(&*other);
            }
            c->identity = (reads_values ? c->owner->part : std::string()) + "\n" + messages;
        }
    }

    // The program in the binding "program:<id>/<resource>", or nothing for another one.
    static std::string bound_program(const std::string& binding) {
        constexpr std::string_view prefix = "program:";
        const std::size_t slash = binding.find('/');
        if (binding.rfind(prefix, 0) != 0 || slash == std::string::npos) return {};
        return binding.substr(prefix.size(), slash - prefix.size());
    }

    // Gives each program its ID in the script and each geometry output its entity path there. The kept steps of the
    // project stay under the ID after a program ends, thus another program never gets it.
    void name_programs(const std::vector<Candidate>& candidates) {
        std::vector<ScriptNames::Wanted> ids;
        std::map<std::string, std::vector<ScriptNames::Wanted>> paths;
        for (const auto& [scene, _] : paths_) paths[scene];
        for (const Candidate& c : candidates) {
            ids.push_back({c.owner, c.id, c.identity});
            if (c.entity.empty()) continue;
            // Two programs of one instrument with one path draw one entity, as the instrument says.
            auto& of_scene = paths[c.scene];
            if (std::none_of(of_scene.begin(), of_scene.end(), [&](const ScriptNames::Wanted& w) {
                    return w.owner == c.owner && w.name == c.entity;
                }))
                of_scene.push_back({c.owner, c.entity, c.id + "\n" + c.identity});
        }
        ids_.update(ids);
        for (const auto& [scene, wanted] : paths) paths_.try_emplace(scene, second_entity_path).first->second.update(wanted);
    }

    std::string script_path(const Candidate& c) const {
        return c.entity.empty() ? std::string() : *paths_.at(c.scene).find(c.owner->part, c.entity);
    }

    // The wanted program with the names of the script: its ID, its entity path and the programs that it binds.
    void set_script_names(const Candidate& c, WantedProgram* w) const {
        w->id = *ids_.find(c.owner->part, c.id);
        for (const auto& [input, target] : std::vector<caliper_net::Json::Member>(w->bind.members())) {
            const std::string& text = target.as_string();
            if (const std::string* id = ids_.find(c.owner->part, bound_program(text)))
                w->bind.set(input, "program:" + *id + text.substr(text.find('/')));
        }
        if (c.entity.empty()) return;
        caliper_net::Json output = *w->declaration.find("output");
        output.set("entity", script_path(c));
        w->declaration.set("output", std::move(output));
    }

    // The entity path of a geometry output, or nothing for another program.
    static std::string entity_of(const WantedProgram& w) {
        const caliper_net::Json* output = w.declaration.find("output");
        const caliper_net::Json* entity = output ? output->find("entity") : nullptr;
        return entity ? entity->as_string() : std::string();
    }

    // The wanted programs of the shown instruments and of the capture, each one time.
    void rebuild() {
        std::vector<Candidate> candidates;
        for (const auto& instrument : instruments_) add_programs(instrument, &candidates);
        add_programs(capture_, &candidates);
        name_programs(candidates);
        resource_info_.clear();
        params_.clear();
        std::vector<WantedProgram> programs;
        std::map<std::string, std::vector<Placed>> placed;
        for (const auto& instrument : instruments_) placed[instrument.part];
        const std::map<std::string, Running> before = std::exchange(running_, {});
        for (Candidate& c : candidates) {
            const std::string& name = *ids_.find(c.owner->part, c.id);
            placed[c.owner->part].push_back({c.id, name, c.panel, c.scene, c.entity, script_path(c)});
            if (const auto old = running_.find(name); old != running_.end() && (old->second.sent || !c.want)) continue;
            Running& now = running_[name];
            if (!c.want) continue;
            set_script_names(c, &*c.want);
            // The same message keeps its title and its panel too, thus the program does not start again when an
            // instrument that shares it closes.
            now.message = message_of(*c.want);
            if (const auto old = before.find(name); old != before.end() && old->second.message == now.message) {
                c.want->declaration = old->second.declaration;
                c.want->panel = old->second.panel;
            }
            now.sent = true;
            now.declaration = c.want->declaration;
            now.panel = c.want->panel;
            if (!c.resources.empty()) resource_info_[name] = std::move(c.resources);
            if (!c.params.slots.empty()) params_[name] = std::move(c.params);
            programs.push_back(std::move(*c.want));
        }
        {
            std::lock_guard<std::mutex> lock(placed_mutex_);
            placed_ = std::move(placed);
        }
        sync_.want(std::move(programs));
    }

    // A program in the script.
    struct Running {
        std::string message;                 // message_of() with the names of the script
        bool sent = false;                   // false for an operator that waits for the shape of its input
        caliper_net::Json declaration;
        std::string panel;
    };
    // A program of a shown instrument.
    struct Placed {
        std::string id, script_id, panel;
        std::string scene, entity, script_entity;   // of a geometry output
    };
    // The status of `r` as the instrument of `p` has it.
    static caliper_builder::ProgramStatus status_of(const ProgramRecord& r, const Placed& p) {
        caliper_builder::ProgramStatus out = to_status(r);
        caliper_builder::blueprint::Blueprint own;
        if (p.id != p.script_id) own.script_ids[p.id] = p.script_id;
        out.id = p.id;
        out.panel = p.panel;
        for (auto* text : {&out.error, &out.warning, &out.last_failure})
            if (*text) (*text)->message = own.with_own_ids(std::move((*text)->message));
        return out;
    }

    // A part of the step history has a number as its name, thus no shown instrument has this one.
    static constexpr const char* kCapturePart = "capture";

    ProgramSync sync_;
    std::vector<caliper_builder::HostedInstrument> instruments_;   // the one that a window showed first is first
    caliper_builder::HostedInstrument capture_{kCapturePart, {}, {}, nullptr};
    std::vector<Operator> operators_;
    ScriptNames ids_{second_program_id};
    std::map<std::string, ScriptNames> paths_;                           // by scene
    std::map<std::string, Running> running_;                             // by ID in the script
    std::map<std::string, ProgramParams> params_;                        // by ID in the script
    mutable std::mutex placed_mutex_;    // the frame thread writes placed_ and window_, and status() reads them on any thread
    std::map<std::string, std::vector<Placed>> placed_;                  // by part
    std::string window_;                 // the part of the instrument of the app window
    std::uint64_t frames_ = 0;
    std::uint64_t refused_params_ = 0;   // values refused for the declared range of their field
    PieceLookup pieces_;                 // the library's and the workspace's pieces
    std::map<std::string, std::map<std::string, ResourceInfo>> resource_info_;   // by ID in the script, then resource id
    mutable std::atomic<std::uint64_t> resources_received_ = 0;
    mutable std::atomic<std::uint64_t> resources_refused_ = 0;
};

}  // namespace caliper_live
#endif
