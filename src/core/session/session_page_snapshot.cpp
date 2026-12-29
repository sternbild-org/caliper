// page.snapshot (page_snapshot.h): the snapshot of the session that Caliper Web's instrument page
// draws from. The handler runs on the frame thread, as the run control asks (run_control.h). It only
// compares versions, resolves the panels whose data changed and hands an immutable snapshot over;
// the snapshot is written as JSON later, off the frame thread (DeferredResult), and the workspace
// pieces that the blueprint pins are read there too, never on the frame thread.
#include "protocol/caliper_codes.gen.h"
#include "core/session/session_internal.h"

#include <core/blueprint/control.h>
#include <compute/programs/pieces.h>
#include <core/session/evaluation_scope.h>
#include <core/session/frame_snapshot.h>
#include <core/session/page_snapshot.h>
#include <core/session/panel_data.h>
#include <core/session/piece_commands.h>
#include <core/session/program_host.h>
#include <core/session/evaluation_frame.h>
#include <core/session/runner_commands.h>
#include <core/session/window_rows.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <string_view>
#include <utility>

namespace caliper_builder {

namespace {

using nlohmann::json;
using namespace session_internal;

// FNV-1a over the parts of a version.
struct Mix {
    std::uint64_t h = 1469598103934665603ull;
    void bytes(const void* p, std::size_t n) {
        const auto* b = static_cast<const unsigned char*>(p);
        for (std::size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    }
    void str(const std::string& s) {
        u64(s.size());
        bytes(s.data(), s.size());
    }
    void u64(std::uint64_t v) { bytes(&v, sizeof v); }
    void i64(std::int64_t v) { bytes(&v, sizeof v); }
    void dbl(double v) { bytes(&v, sizeof v); }
    std::string hex() const {
        char out[17];
        std::snprintf(out, sizeof out, "%016llx", static_cast<unsigned long long>(h));
        return out;
    }
};

// The form of a panel, as far as a page can see a change of it.
void mix_shown(Mix& m, const ShownPanel& shown) {
    m.str(shown.panel());
    m.u64(static_cast<std::uint64_t>(shown.phase()));
    m.u64(shown.data() ? shown.data()->generation : 0);
    const PanelOptionValues& o = shown.options();
    m.str(o.colormap.value_or(std::string()));
    for (const auto* pair : {&o.range, &o.x_range, &o.y_range}) {
        m.u64(pair->has_value());
        if (*pair) {
            m.dbl((**pair)[0]);
            m.dbl((**pair)[1]);
        }
    }
    m.str(shown.notice().code);
    m.str(shown.notice().message);
    m.str(shown.notice().where);
    const PanelWait* wait = shown.wait();
    m.u64(wait ? 1 + wait->loader_busy : 0);
    if (!wait) return;
    for (const caliper::BoundSource& b : wait->sources) {
        m.str(b.source);
        m.str(b.slot);
        m.u64(static_cast<std::uint64_t>(b.state));
        m.i64(b.step.value_or(std::numeric_limits<std::int64_t>::min()));
    }
}

bool has_workspace_pins(const blueprint::Blueprint& bp) {
    return std::any_of(bp.programs.begin(), bp.programs.end(), [](const blueprint::Program& p) {
        return p.piece && p.piece->from == blueprint::PieceFrom::workspace;
    });
}

// The sources whose kept value at the cursor a bound text reads (blueprint_annotations.cpp): the
// fields of a text panel's bound text and of the panels' annotations that name a source.
std::vector<std::string> bound_text_sources(const blueprint::Blueprint& bp) {
    std::set<std::string> out;
    auto add = [&out](const blueprint::BoundText& t) {
        for (const auto& [name, field] : t.fields)
            if (const std::string* s = std::get_if<std::string>(&field)) out.insert(*s);
    };
    for (const blueprint::Panel& p : bp.panels) {
        if (p.options.bound_text) add(*p.options.bound_text);
        for (const blueprint::Annotation& a : p.annotations)
            if (a.text) add(*a.text);
    }
    return {out.begin(), out.end()};
}

// Match the resources read by the draw host and the selected UI program of each panel.
std::set<std::string> snapshot_resource_keys(const blueprint::Blueprint& bp,
                                             const std::map<std::string, FoundPiece>& pieces) {
    std::map<std::string, const blueprint::Resource*> published;
    for (const auto& [id, resolved] : pieces)
        if (!resolved.error)
            for (const blueprint::Resource& resource : resolved.piece.resources)
                if (resource.publish) published.emplace(id + "/" + resource.id, &resource);

    std::set<std::string> keys;
    std::map<std::string, blueprint::CameraMode> cameras;
    std::set<std::string> ui_panels;
    for (const blueprint::Program& program : bp.programs) {
        if (!program.panel || !program.piece) continue;
        const blueprint::Panel* panel = bp.find_panel(*program.panel);
        if (!panel || (panel->primitive != blueprint::Primitive::scene && panel->primitive != blueprint::Primitive::ui))
            continue;
        const FoundPiece& resolved = pieces.at(program.id);
        const blueprint::Piece& piece = resolved.piece;
        const bool first_ui = panel->primitive == blueprint::Primitive::ui && piece.ui && ui_panels.insert(panel->id).second;
        if (resolved.error) continue;
        const bool ui = first_ui && piece.files.count("ui.luau") && !piece.files.at("ui.luau").empty();
        if (ui) {
            // A UI script can compute a qualified resource name at draw time.
            for (const auto& resource : published) keys.insert(resource.first);
            return keys;
        }
        const bool draw = piece.draw && programs::resolve_imports(piece).verdict.ok() &&
                          cameras.try_emplace(panel->id, piece.draw->camera).first->second == piece.draw->camera;
        if (!draw) continue;

        for (const blueprint::Resource& resource : piece.resources)
            if (resource.publish) keys.insert(program.id + "/" + resource.id);
        for (const auto& [slot, binding] : program.bind) {
            constexpr std::string_view prefix = "program:";
            if (binding.compare(0, prefix.size(), prefix) != 0) continue;
            const auto dependency = published.find(binding.substr(prefix.size()));
            if (dependency == published.end()) continue;
            const auto input = std::find_if(
                piece.inputs.begin(), piece.inputs.end(), [&name = slot](const blueprint::PieceInput& i) {
                    return i.name == name && i.kind == blueprint::InputKind::buffer;
                });
            if (input != piece.inputs.end() && dependency->second->kind == blueprint::ResourceKind::buffer &&
                programs::check_buffer_binding(*input, dependency->second->layout).ok())
                keys.insert(dependency->first);
        }
    }
    return keys;
}

void finish_snapshot_resources(PageSnapshot& snap, const blueprint::Blueprint& bp,
                               const std::map<std::string, FoundPiece>& pieces) {
    auto& resources = snap.frame->resources;
    const auto keys = snapshot_resource_keys(bp, pieces);
    std::uint64_t bytes = 0;
    resources.erase(std::remove_if(resources.begin(), resources.end(), [&](const SnapshotResource& resource) {
        if (!keys.count(resource.kept.key) || !resource.at || !resource.at->bytes ||
            resource.at->nbytes() > kViewerResourceBytesMax - bytes)
            return true;
        bytes += resource.at->nbytes();
        return false;
    }), resources.end());

    if (resources.empty()) return;
    Mix m;
    m.str(snap.frame_version);
    for (const auto& [kept, at] : resources) {
        m.str(kept.key);
        m.i64(kept.first);
        m.i64(kept.last);
        m.i64(kept.versions);
        m.u64(kept.keep);
        m.i64(kept.stride);
        m.u64(kept.bytes);
        m.u64(kept.fields.size());
        for (const ResourceField& field : kept.fields) {
            m.str(field.name);
            m.str(field.type);
            m.u64(field.offset);
        }
        m.u64(at->serial);
    }
    snap.frame_version = m.hex();
}

// The snapshot as the handler hands it over, written when its text is needed. The pinned workspace
// pieces are read from the workspace folder here, off the frame thread, through the same reads as the
// app's folder form.
class PageSnapshotWrite final : public DeferredResult {
public:
    // `shared_frame` is the frame part when the session keeps the frame for its next answers, and
    // `snapshot` then has none of its own.
    PageSnapshotWrite(PageSnapshot snapshot, std::shared_ptr<const PageFrame> shared_frame, std::string workspace,
                      std::shared_ptr<const blueprint::Blueprint> pinned_blueprint, std::string known_blueprint,
                      std::string known_frame, PageAudience audience)
        : snapshot_(std::move(snapshot)), shared_frame_(std::move(shared_frame)), workspace_(std::move(workspace)),
          pinned_blueprint_(std::move(pinned_blueprint)), known_blueprint_(std::move(known_blueprint)),
          known_frame_(std::move(known_frame)), audience_(audience) {}

    json write(Error&) const override {
        const PageFrame* frame = shared_frame_ ? shared_frame_.get() : snapshot_.frame ? &*snapshot_.frame : nullptr;
        const bool has_text_values = frame && !frame->kept_values.empty();
        if (!pinned_blueprint_ && !has_text_values) return page_snapshot_json(snapshot_, frame, audience_);
        PageSnapshot snapshot = snapshot_;
        // The values of a shared frame are copied here, off the frame thread, because the steps below
        // change the answer. The panel data, the tensors and the resource bytes stay shared.
        if (shared_frame_) snapshot.frame = *shared_frame_;
        if (pinned_blueprint_) finish_programs(snapshot);
        // History can replace a bound text value at the same step without a panel change.
        // Hash the bytes of the captured tensors off the frame thread, before the final comparison.
        if (has_text_values) {
            Mix m;
            m.str(snapshot.frame_version);
            for (const auto& [source, step, value] : snapshot.frame->kept_values) {
                m.str(source);
                m.i64(step);
                m.u64(static_cast<std::uint64_t>(value.dtype()));
                m.u64(value.shape().size());
                for (const auto dim : value.shape()) m.i64(dim);
                m.u64(value.nbytes());
                m.bytes(value.data(), value.nbytes());
            }
            snapshot.frame_version = m.hex();
        }
        if (snapshot.frame_version == known_frame_) snapshot.frame.reset();
        return page_snapshot_json(snapshot, snapshot.frame ? &*snapshot.frame : nullptr, audience_);
    }

private:
    void finish_programs(PageSnapshot& snapshot) const {
        const bool has_resources = snapshot.frame && !snapshot.frame->resources.empty();
        const PieceLibrary& library = PieceLibrary::builtin();
        const blueprint::Blueprint& bp = *pinned_blueprint_;
        std::map<std::string, FoundPiece> programs;
        std::map<std::pair<std::string, std::uint32_t>, const FoundPiece*> pins;
        for (const blueprint::Program& program : bp.programs) {
            if (!program.piece) continue;
            const blueprint::PieceRef& ref = *program.piece;
            const bool workspace_piece = ref.from == blueprint::PieceFrom::workspace;
            if (!workspace_piece && !has_resources) continue;
            const auto key = std::make_pair(ref.name, ref.version);
            if (workspace_piece && !has_resources) {
                const auto pin = pins.find(key);
                if (pin != pins.end() && !pin->second->error) continue;
            }
            const auto& found = programs.emplace(program.id, resolve_viewer_piece(library, workspace_, bp, program)).first->second;
            if (!workspace_piece) continue;
            auto [it, inserted] = pins.try_emplace(key, &found);
            // A file set travels once when at least one program has permission to read it.
            if (!inserted && it->second->error &&
                (!found.error || found.error.code == caliper_codes::kProgramNeedsReview)) it->second = &found;
        }

        if (!pins.empty()) {
            Mix version;
            version.str(snapshot.blueprint_version);
            for (const auto& [key, found] : pins) {
                const auto& [name, revision] = key;
                SnapshotPiece piece;
                piece.name = name;
                piece.version = revision;
                piece.error = found->error;
                if (!piece.error) {
                    piece.manifest = blueprint::piece_to_toml(found->piece);
                    if (piece.manifest.empty()) {
                        piece.error = Error(programs::kPieceBadManifest, "The verified piece manifest could not be written.");
                        for (auto& [id, candidate] : programs)
                            if (candidate.from == blueprint::PieceFrom::workspace &&
                                candidate.piece.name == name && candidate.piece.version == revision)
                                candidate.error = piece.error;
                    }
                }
                version.str(piece.name);
                version.u64(piece.version);
                if (piece.error) {
                    version.str(piece.error.code);
                    version.str(piece.error.message);
                    version.str(piece.error.where);
                } else {
                    version.str(found->piece.hash);
                }
                snapshot.pieces.push_back(std::move(piece));
            }
            snapshot.blueprint_version = version.hex();
            if (snapshot.blueprint_version == known_blueprint_) {
                snapshot.blueprint_text.reset();
            } else {
                for (SnapshotPiece& piece : snapshot.pieces)
                    if (!piece.error) piece.files = pins.at({piece.name, piece.version})->piece.files;
            }
        }
        if (has_resources) finish_snapshot_resources(snapshot, bp, programs);
    }

    const PageSnapshot snapshot_;
    const std::shared_ptr<const PageFrame> shared_frame_;
    const std::string workspace_;
    const std::shared_ptr<const blueprint::Blueprint> pinned_blueprint_;
    const std::string known_blueprint_;
    const std::string known_frame_;
    const PageAudience audience_;
};

}  // namespace

// The session and a private cursor use the same raw inputs. The cursor and
// transforms apply after the read. Replacing a document, run or catalog
// releases all its slots. A late reply cannot populate a replacement slot.
struct PageInputs {
    struct Slot {
        std::uint64_t generation;
        std::shared_ptr<const PanelInput> data;
    };
    std::uint64_t scope = 0;
    std::uint64_t replies = 0;
    std::map<std::pair<std::string, std::string>, std::shared_ptr<Slot>> slots;

    static PageInputs& select(std::shared_ptr<PageInputs>& inputs, const Mix& key) {
        if (!inputs || inputs->scope != key.h) {
            inputs = std::make_shared<PageInputs>();
            inputs->scope = key.h;
        }
        return *inputs;
    }

    static Mix key(const std::string& version, const std::string& workspace, const std::string& instrument,
                   std::uint64_t document, std::uint64_t revision) {
        Mix m;
        m.str(version);
        m.str(workspace);
        m.str(instrument);
        m.u64(document);
        m.u64(revision);
        return m;
    }

    static PanelInputReader reader(const std::shared_ptr<PageInputs>& inputs, CommandJobs& jobs, LoaderStore& store,
                                   bool* waiting = nullptr) {
        return [inputs, &jobs, &store, waiting](const std::string& root, const std::string& select,
                                                std::uint64_t generation, PanelQuery query) {
            auto& slot = inputs->slots[{root, select}];
            if (!slot || slot->generation != generation) {
                slot = std::make_shared<Slot>(Slot{generation, {}});
                const std::weak_ptr<Slot> target = slot;
                const std::weak_ptr<PageInputs> page = inputs;
                auto result = std::make_shared<PanelInput>();
                auto handle = std::make_shared<LoaderStore>(store.read_handle());
                jobs.read([target, handle, result, query = std::move(query)](JobControl& control) {
                    if (!target.expired()) *result = query(*handle, &control);
                }, [target, page, result](Error error) {
                    auto owner = page.lock();
                    auto current = target.lock();
                    if (!owner || !current) return;
                    if (error) result->error = std::move(error);
                    if (!result->error && current->generation != result->generation) {
                        // The metric moved while the query ran. The next probe reads
                        // the new generation and makes a new slot for it.
                        ++owner->replies;
                        return;
                    }
                    current->data = result;
                    ++owner->replies;
                });
            }
            if (waiting && !slot->data) *waiting = true;
            return slot->data;
        };
    }

    static std::shared_ptr<const PanelData> resolve(const std::shared_ptr<PageInputs>& inputs, CommandJobs& jobs,
            const blueprint::Blueprint& bp, const std::string& id, LoaderStore& store, const ResolveLimits& limits,
            DataSources& sources, const ChainContext& chain) {
        bool waiting = false;
        const auto read = reader(inputs, jobs, store, &waiting);
        auto data = resolve_panel(bp, id, store, limits, &sources, &chain, &read);
        if (waiting) {
            // A scene can have several entities. Keep every partial result
            // private until the whole panel is ready.
            data.slots.clear();
            data.entities.clear();
            data.sources.clear();
            data.error = Error(caliper_codes::kResolveBusy, "The panel data is not ready.", id);
            data.generation = panel_generation(bp, id, sources, &chain);
        }
        return std::make_shared<const PanelData>(std::move(data));
    }
};

PanelInputReader Session::Impl::text_reader(const blueprint::Blueprint& bp, const CommandInvocation& request) {
    const std::string name = str_arg(request.args, "instrument");
    Mix version;
    version.str(blueprint::to_snapshot_text(bp));
    const auto revision = catalog->revision();
    std::lock_guard<std::mutex> lock(doc_mutex);
    const bool open = doc && (name.empty() || doc->instrument_id == name);
    const auto& document = open ? doc : saved_doc;
    Mix key = PageInputs::key(version.hex(), events->session(), open ? doc->instrument_id.value_or("") : name,
                              document ? document->id : 0, revision);
    key.str(open ? history.run() : std::string());
    // A command for a different saved version must not evict a window's pending query.
    auto& page = !request.preview.empty() ? preview_inputs : !open ? saved_inputs :
                 name.empty() && doc->staged ? staged_inputs : working->inputs;
    const bool current = name.empty() && request.preview.empty();
    auto& slots = current || (page && page->scope == key.h) ? page : text_inputs;
    PageInputs::select(slots, key);
    return PageInputs::reader(slots, *jobs, *store);
}

// What one reading of the shown instrument keeps between frames: the blueprint part of the document
// that it last read, the data of each panel with the key it was resolved under, so that a panel whose
// sources, cursor and references did not change is not resolved again, and the last frame with the
// identity of everything in it, so that a frame in which nothing changed is the same object.
// Session sequence only.
struct PageSnapshotCache {
    std::shared_ptr<const Document> doc;   // held, so that its address is never reused while kept
    bool staged = false;
    std::shared_ptr<const PageBlueprint> blueprint;
    std::shared_ptr<const OpenBlueprint> editor;
    std::weak_ptr<const Preview> preview;
    std::map<std::string, std::pair<std::uint64_t, std::shared_ptr<const PanelData>>> panels;
    std::map<std::string, WindowRows> windows;   // of the document
    // Only fields visible to the page contribute to the version. Keep the values for the next comparison.
    nlohmann::json run_fields;
    std::uint64_t run_version = 0;
    std::uint64_t identity = 0;
    std::shared_ptr<const PageFrame> frame;
    std::string frame_version;
    // A different document, run or private cursor cannot supply an earlier display.
    std::uint64_t track_scope = 0;
    std::map<std::string, PanelTrack> tracks;

    void show(PageFrame& frame, const blueprint::Blueprint& bp, const ChainContext& chain,
              std::uint64_t scope, Mix& version) {
        if (scope != track_scope) {
            tracks.clear();
            track_scope = scope;
        }
        for (auto it = tracks.begin(); it != tracks.end();)
            it = bp.find_panel(it->first) ? std::next(it) : tracks.erase(it);
        for (std::size_t i = 0; i < bp.panels.size(); ++i) {
            const auto& panel = bp.panels[i];
            PanelTrack& track = tracks[panel.id];
            advance_panel(track, frame.panels[i], panel_option_values(panel, &chain));
            frame.shown.push_back(track.shown);
            mix_shown(version, *track.shown);
        }
    }
};

// The cursor of one reading: the cursor of the session, or the own cursor of a page, which holds a
// step or follows the newest step.
struct PageCursor {
    bool own = false;
    std::optional<std::int64_t> step;   // with `own`: the held step, or none for live
};

Session::Impl::PageRun Session::Impl::page_run(const RunState& attached_run) {
    PageRun out;
    out.state = attached_run.state;
    std::lock_guard<std::mutex> lock(page_run_mutex);
    if (ModelRunner* runner = model_runner.load()) {
        if (auto fresh = runner->try_list()) page_run_entries = std::move(*fresh);
        if (const RunEntry* entry = awaited_run(out.state, attached_run.attached, history.run(), page_run_entries)) {
            out.state = entry->state;
            if (out.state == "failed") out.failure = run_failure(*entry).shared;
        }
    }
    out.readout = page_run_readout;
    switch (page_run_transition) {
        case Session::PageRunTransition::not_started: return {caliper::kRunNotStarted, {}, false, out.readout};
        case Session::PageRunTransition::starting: return {"starting", {}, false, out.readout};
        case Session::PageRunTransition::failed:
            return {page_run_failure.empty() ? "exited" : "failed", page_run_failure, true, out.readout};
        case Session::PageRunTransition::none: break;
    }
    return out;
}

ShownDocument Session::Impl::shown_document() {
    ShownDocument out;
    {
        std::lock_guard<std::mutex> lock(doc_mutex);
        out.doc = doc;
    }
    out.state = window.get();
    out.history = &window->history;
    if (const Document* d = out.doc.get()) {
        out.blueprint = !d->staged ? &d->blueprint : (d->displayed_blueprint ? &*d->displayed_blueprint : nullptr);
        out.instrument = !d->staged ? d->instrument_id : d->displayed_instrument_id;
    }
    return out;
}

void Session::Impl::select_document(PageSnapshotCache& c, const ShownDocument& shown) {
    const auto& d = shown.doc;
    const auto* bp = shown.blueprint;
    if (c.doc != d || c.staged != d->staged || c.blueprint->resolved.script_ids != programs_in_script(shown.instrument, d->id).ids) {
        auto b = std::make_shared<PageBlueprint>();
        b->instrument = shown.instrument.value_or(std::string());
        b->document = d->id;
        b->dirty = bp != &d->blueprint ? !d->displayed_path || blueprint::to_toml(*bp) != d->displayed_saved_text : d->dirty();
        b->blueprint = std::shared_ptr<const blueprint::Blueprint>(d, bp);
        b->resolved = evaluation_blueprint(*bp, shown.instrument, d->id);
        b->text = blueprint::to_snapshot_text(*bp);
        Mix m;
        m.str(b->text);
        b->version = m.hex();
        b->has_workspace_pins = has_workspace_pins(*bp);
        for (const blueprint::Program& program : bp->programs)
            if (program.piece && !program.piece->hash.empty()) b->program_pins.emplace(program.id, program.piece->hash);
        b->text_sources = bound_text_sources(*bp);
        c.doc = d;
        c.staged = d->staged;
        c.editor.reset();
        c.blueprint = std::move(b);
        c.panels.clear();
        c.windows.clear();
        c.frame.reset();
    }
}

ShownDocument Session::Impl::shown_page(const std::string& instrument) {
    const ShownDocument app = shown_document();
    if (instrument.empty() || (app.blueprint && app.instrument == instrument)) return app;
    const auto page = browser_pages.find(instrument);
    if (page == browser_pages.end()) return {};
    const auto& [state, doc] = page->second;
    return {doc, &doc->blueprint, doc->instrument_id, state.get(), &state->history};
}

PageRead FrameSnapshot::page_of(const std::string& instrument) const {
    if (blueprint && (instrument.empty() || blueprint->instrument == instrument)) return {blueprint, page, frame_version};
    const auto it = pages.find(instrument);
    return it == pages.end() ? PageRead{} : it->second;
}

void Session::set_late_panels(std::map<std::string, LatePanels> late) {
    impl_->queue->check_sequence();
    impl_->late_panels = std::move(late);
}

void Session::set_app_evaluates(bool evaluates) {
    impl_->queue->check_sequence();
    impl_->app_evaluates = evaluates;
}

void Session::set_page_project(PageProject project) {
    impl_->queue->check_sequence();
    if (impl_->page_project && *impl_->page_project == project) return;
    // The version is of the content, thus a page that stays open during a restart of the app never takes a new list for
    // the one that it has.
    Mix m;
    m.str(project.workspace);
    m.str(project.allow_all);
    m.str(project.device);
    for (const auto* status : {&project.link, &project.agent}) {
        m.str(status->text);
        m.str(status->note);
        m.u64(static_cast<std::uint64_t>(status->tone));
    }
    m.u64(project.tabs_busy);
    m.u64(project.save.has_value());
    if (const auto& save = project.save) {
        for (const auto* text : {&save->id, &save->name, &save->error}) m.str(*text);
        m.u64(static_cast<std::uint64_t>(save->state));
        m.u64(save->copy);
    }
    m.str(project.run.script);
    m.u64(project.run.args.size());
    for (const std::string& arg : project.run.args) m.str(arg);
    m.u64(project.run.again);
    m.str(project.stop.run);
    m.u64(project.stop.stopping);
    for (const PageTab& tab : project.tabs) {
        for (const auto* text : {&tab.id, &tab.name, &tab.refusal, &tab.loss}) m.str(*text);
        m.u64(tab.original);
        m.u64(tab.unsaved);
        m.u64(tab.unread);
    }
    impl_->page_project = std::make_shared<const PageProject>(std::move(project));
    impl_->page_tabs_version = m.hex();
}

void Session::show_window_file(std::weak_ptr<const blueprint::Blueprint> file) {
    impl_->queue->check_sequence();
    impl_->window_file = std::move(file);
    impl_->close_window_file();
}

void Session::Impl::close_window_file() {
    if (!file) return;
    ended_parts.push_back(file->part);
    file.reset();
    show_instruments();
}

std::shared_ptr<const PageBlueprint> Session::page_blueprint() {
    impl_->queue->check_sequence();
    const auto shown = impl_->shown_document();
    if (!shown.blueprint) return {};
    auto& cache = shown.state->pages;
    if (!cache) cache = std::make_shared<PageSnapshotCache>();
    impl_->select_document(*cache, shown);
    return cache->blueprint;
}

// One reading of an instrument with its state, at `page`. A reading in which nothing changed
// since the last one of `c` gives the frame of that one, the same object. A saved instrument that no window
// shows has no state. It has the reach of panel.data: its blueprint and the data of its panels at the default
// cursor or at the step of the page, and no value, pick, kept step, resource, run or notice.
PageRead Session::Impl::read_page(PageSnapshotCache& c, const ShownDocument& shown, const PageCursor& page,
                                  std::shared_ptr<PageInputs>& slots, const FrameGraph* graph) {
    const std::shared_ptr<const Document>& d = shown.doc;
    const blueprint::Blueprint* bp = shown.blueprint;
    select_document(c, shown);
    const PageBlueprint& pb = *c.blueprint;

    // The frame's version: everything that the frame holds, read without resolving anything.
    const blueprint::Blueprint& resolved = pb.resolved;
    InstrumentState* const state = shown.state;
    std::optional<ShownValues> shown_values;
    if (state) shown_values.emplace(*state, *bp);
    const ValueStore* const values = state ? &shown_values->get() : nullptr;
    const InstrumentHistory* const steps = state ? shown.history : nullptr;
    CursorSteps now = steps ? steps->cursor_steps() : CursorSteps{};
    const CursorState& cursor = now.cursor;
    const KeptSteps& kept = now.kept;
    const bool page_live = page.own && !page.step;
    std::optional<std::int64_t> page_step;
    if (page.own && page.step) page_step = kept.empty() ? *page.step : std::clamp(*page.step, cursor.first, cursor.latest);
    const ChainContext chain{values, steps, page_step.value_or(page_live ? cursor.latest : cursor.step),
                             page_live || (!page_step && cursor.live), &c.windows};
    const std::int64_t at_step = chain.cursor_live ? std::numeric_limits<std::int64_t>::max() : chain.cursor_step;
    // Resolve each panel against the same publication as its generation.
    const DataSources::Frame frame(sources);
    const std::uint64_t revision = catalog->revision();
    Mix retained;
    if (steps && !chain.cursor_live) {
        // A retained evaluation can change without a catalog generation change.
        std::set<std::string> seen;
        for (const blueprint::Source& source : resolved.sources) {
            const std::string& id = source.evaluation_catalog;
            if (id.empty() || !seen.insert(id).second) continue;
            retained.str(id);
            const auto evaluation = sources.read_evaluation(history, id, chain.cursor_step);
            retained.u64(evaluation ? evaluation->rank : 0);
            if (evaluation) retained.str(evaluation_frame_id(evaluation->frame));
        }
    }
    Mix m = PageInputs::key(pb.version, events->session(), pb.instrument, d->id, revision);
    const std::string run = steps ? history.run() : std::string();
    Mix input_scope = m;
    input_scope.str(run);
    auto& inputs = PageInputs::select(slots, input_scope);
    m.u64(retained.h);
    if (values)
        for (const auto& [key, version] : values->version_snapshot()) {
            m.u64(static_cast<std::uint64_t>(key.kind));
            m.str(key.id);
            m.u64(version);
        }
    m.i64(cursor.step);
    m.i64(cursor.first);
    m.i64(cursor.latest);
    m.u64(cursor.live);
    m.u64(cursor.playing);
    m.dbl(cursor.speed);
    m.i64(page_step.value_or(std::numeric_limits<std::int64_t>::min()));
    m.u64(page_live);
    m.u64(kept.size());
    m.u64(kept.version());
    m.str(run);
    std::vector<SnapshotResource> resources;
    ResourceFrames resource_frames;
    if (steps)
        for (auto& [kept, version] : steps->resources_at(pb.program_pins, at_step, resource_frames))
            resources.push_back({std::move(kept), std::move(version)});
    std::vector<SnapshotKeptValue> text_values;
    bool has_columns = false;
    for (const auto& source : pb.text_sources) {
        if (auto generation = bound_column_generation(resolved, source, sources)) {
            has_columns = true;
            m.u64(*generation);
            continue;
        }
        // A label can name an evaluation with no history. Its newest reply applies even at a held cursor.
        if (steps) {
            if (auto v = kept_value_at(*steps, &resolved, source, chain.cursor_step, &sources);
                v && v->second.sample_rate_hz() == 0)
                text_values.push_back({source, v->first, std::move(v->second)});
        }
    }
    RunControl* const control = state ? run_control.load() : nullptr;
    std::optional<RunState> run_state;
    std::string run_attachment;
    json progress;
    // What the app page's loading surfaces read: the state of the run that the page waits for, and the
    // compile units of the attached script's programs, as ProjectLoading::run_status() and report() read them.
    std::optional<caliper::LoadUnits> load_shaders;
    std::vector<ProgramStatus> programs;
    if (ProgramHost* const host = program_host.load(); host && state)
        programs = graph && state == working.get() ? graph->programs : host->status(state->part);
    if (control) {
        // Two scripts can have identical run state. The control must address the one on screen.
        run_attachment = control->control_session();
        m.str(run_attachment);
        run_state = control->state();
        if (run_state->attached) load_shaders = program_compile_units(programs, *bp);
        // Only the parameters and actions that the blueprint's controls bind, which the page draws: the
        // read reaches no more of the run than the controls of the open instrument show.
        std::set<std::string> params, actions;
        for (const blueprint::Control& ctl : bp->controls)
            if (const auto t = blueprint::parse_control_target(ctl.bind)) {
                if (t->kind == blueprint::ControlTarget::Kind::param) params.insert(t->name);
                if (t->kind == blueprint::ControlTarget::Kind::action) actions.insert(t->name);
            }
        std::vector<RunParam> kept_params;
        for (RunParam& rp : run_state->params)
            if (params.count(rp.name)) kept_params.push_back(std::move(rp));
        run_state->params = std::move(kept_params);
        std::vector<RunAction> kept_actions;
        for (RunAction& ra : run_state->actions)
            if (actions.count(ra.name)) kept_actions.push_back(std::move(ra));
        run_state->actions = std::move(kept_actions);
        progress = control->progress_state();
        json fields = run_state_snapshot_json(*run_state);
        if (!c.frame || !c.frame->run_state || fields != c.run_fields || progress != c.frame->progress) {
            // The version belongs to this workspace session. Hash the values without a text encoding.
            Mix version;
            version.u64(std::hash<json>{}(fields));
            version.u64(std::hash<json>{}(progress));
            c.run_fields = std::move(fields);
            c.run_version = version.h;
        }
        m.u64(c.run_version);
    }
    PageRun awaited = state ? page_run(run_state.value_or(RunState{})) : PageRun{};
    // The network thread adds a step to the history when it receives the data, also after the app gave the readout.
    // The step of the run and the newest kept step of a frame thus come from one read of the cursor. A readout without
    // a step is of a run that did not start or that is not attached.
    if (awaited.readout && awaited.readout->step) awaited.readout->step = std::max(*awaited.readout->step, cursor.latest);
    // An old run can itself have failed. Only this state describes the requested launch.
    std::string load_state = awaited.requested ? "restart_failed" : std::move(awaited.state);
    m.str(load_state);
    m.str(awaited.failure);
    m.u64(awaited.readout ? 1 : 0);
    if (const auto& readout = awaited.readout) {
        const auto step = [&m](const std::optional<std::int64_t>& at) {
            m.u64(at ? 1 : 0);
            m.i64(at.value_or(0));
        };
        m.str(readout->state);
        step(readout->step);
        m.u64(readout->rate ? 1 : 0);
        m.dbl(readout->rate.value_or(0.0));
        for (const auto* sample : {&readout->accuracy, &readout->loss}) {
            m.u64(*sample ? 1 : 0);
            if (!*sample) continue;
            m.dbl((*sample)->value);
            step((*sample)->step);
        }
    }
    m.u64(load_shaders ? 1 : 0);
    if (load_shaders) {
        m.i64(load_shaders->done);
        m.i64(load_shaders->total);
    }
    if (state && (state->notice_document != pb.document || state->notice_run != run ||
                  state->notice_attachment != run_attachment))
        state->notices.clear();
    std::map<std::string, SnapshotNotice> notices = state ? state->notices : std::map<std::string, SnapshotNotice>{};
    // A panel without the program that it reads shows the reason. A refused command of the person comes first.
    for (const ProgramStatus& program : programs) {
        if (program.state != "refused" || !program.error) continue;
        for (const blueprint::Panel& panel : resolved.panels)
            if (program.panel == panel.id || panel_reads_program(resolved, panel, program.id, &chain))
                notices.emplace(panel.id, SnapshotNotice{"Program " + program.id, Error(program.error->code, program.error->message)});
    }
    for (const auto& [panel, n] : notices) {
        m.str(panel);
        m.str(n.command);
        m.str(n.error.code);
        m.str(n.error.message);
        m.str(n.error.where);
    }
    LatePanels late;
    if (const auto it = late_panels.find(pb.instrument); state && it != late_panels.end()) late = it->second;
    for (const auto& [panel, at] : late) {
        m.str(panel);
        m.i64(at.step);
        m.i64(at.arrived.time_since_epoch().count());
    }
    const bool evaluates = app_evaluates && state && state == window.get();
    m.u64(evaluates);
    ProgramEntities program_entities;
    if (state) program_entities = programs_in_script(shown.instrument, d->id).entities;
    for (const auto& [scene, paths] : program_entities)
        for (const auto& [entity, own] : paths) {
            m.str(scene);
            m.str(entity);
            m.str(own);
        }
    // The identity of the frame: the small values above, the generation of each panel, and the address
    // of each payload that can change with none of them. The frame that the cache holds keeps those
    // payloads alive, thus an equal address is the same payload.
    Mix identity = m;
    identity.u64(inputs.replies);
    std::vector<std::uint64_t> generations;
    for (const blueprint::Panel& p : bp->panels) {
        generations.push_back(panel_generation(resolved, p.id, sources, &chain));
        identity.u64(generations.back());
    }
    for (const SnapshotResource& resource : resources) {
        identity.str(resource.kept.key);
        identity.u64(reinterpret_cast<std::uintptr_t>(resource_frames.at(resource.kept.key).get()));
        identity.i64(resource.kept.first);
        identity.i64(resource.kept.last);
        identity.i64(resource.kept.versions);
        identity.u64(resource.at ? resource.at->serial : 0);
        identity.u64(resource.at ? reinterpret_cast<std::uintptr_t>(resource.at->bytes.get()) : 0);
    }
    for (const SnapshotKeptValue& value : text_values) {
        identity.str(value.source);
        identity.i64(value.step);
        identity.u64(reinterpret_cast<std::uintptr_t>(value.value.storage_owner().get()));
    }
    if (c.frame && c.identity == identity.h) return {c.blueprint, c.frame, c.frame_version};
    {
        PageFrame f;
        f.workspace_generation = events->session();
        f.catalog_revision = revision;
        const auto cache_key = [&](std::uint64_t generation) {
            Mix key;
            key.u64(generation);
            key.u64(revision);
            key.str(run);
            key.i64(cursor.first);
            key.u64(retained.h);
            key.i64(chain.cursor_step);
            key.u64(chain.cursor_live);
            return key.h;
        };
        const auto resolve = [&](const std::string& id) {
            auto data = PageInputs::resolve(slots, *jobs, resolved, id, *store, options.resolve, sources, chain);
            if (data->error.code == caliper_codes::kResolveBusy) c.panels.erase(id);
            else c.panels.insert_or_assign(id, std::make_pair(cache_key(data->generation), data));
            return data;
        };
        std::vector<std::size_t> reused;
        for (std::size_t i = 0; i < bp->panels.size(); ++i) {
            const std::string& id = bp->panels[i].id;
            const auto it = c.panels.find(id);
            if (it != c.panels.end() && it->second.first == cache_key(generations[i])) {
                reused.push_back(i);
                f.panels.push_back(it->second.second);
            } else {
                f.panels.push_back(resolve(id));
            }
        }
        // A feed without a served set pins its publication on the first read. If a miss
        // pinned newer data, resolve the cached group together against the same frame.
        if (reused.size() < f.panels.size() && std::any_of(reused.begin(), reused.end(), [&](std::size_t i) {
                return generations[i] != panel_generation(resolved, bp->panels[i].id, sources, &chain);
            }))
            for (const auto i : reused) f.panels[i] = resolve(bp->panels[i].id);
        // Reduce columns only for a new frame. The cursor, source generations and worker
        // replies above also invalidate a frame when a column is its only table input.
        if (has_columns) {
            BoundColumns columns;
            const auto read = PageInputs::reader(slots, *jobs, *store);
            for (std::size_t i = 0; i < resolved.panels.size(); ++i) {
                const auto& panel = resolved.panels[i];
                if (!panel.options.bound_text && panel.annotations.empty()) continue;
                Error error = resolve_bound_columns(resolved, panel, *store, options.resolve, sources, chain, read, columns);
                if (error && !f.panels[i]->error) {
                    // Keep a field error out of the ordinary slot cache.
                    auto copy = std::make_shared<PanelData>(*f.panels[i]);
                    copy->error = std::move(error);
                    f.panels[i] = std::move(copy);
                }
            }
            for (const auto& [source, column] : columns) {
                if (column.tensor.valid()) text_values.push_back({source, chain.cursor_step, column.tensor});
            }
        }
        for (const auto& data : f.panels) {
            m.u64(data->generation);
            m.u64(data->error.code == caliper_codes::kResolveBusy);
        }
        Mix scope;
        scope.str(run);
        scope.u64(d->id);
        if (page.own) {
            scope.u64(page_live);
            scope.i64(chain.cursor_step);
        }
        c.show(f, *bp, chain, scope.h, m);
        if (values) {
            for (const blueprint::StateVar& sv : bp->states) {
                blueprint::Reference ref;
                ref.kind = blueprint::Reference::Kind::state;
                ref.target = sv.id;
                f.states[sv.id] = values->value(ref);
            }
            for (const blueprint::Control& ctl : bp->controls)
                if (json v = values->control_value(ctl.id); !v.is_null()) f.controls[ctl.id] = std::move(v);
            for (const blueprint::Panel& p : bp->panels)
                if (std::optional<PickFields> pick = values->last_pick(p.id)) f.picks[p.id] = std::move(*pick);
        }
        f.run = run;
        f.cursor = cursor;
        f.page_step = page_step;
        f.page_live = page_live;
        f.kept_steps = kept;
        f.resources = std::move(resources);
        f.resource_frames = std::move(resource_frames);
        f.kept_values = std::move(text_values);
        f.run_state = std::move(run_state);
        f.run_attachment = std::move(run_attachment);
        f.progress = std::move(progress);
        f.load_state = std::move(load_state);
        f.load_reason = std::move(awaited.failure);
        f.readout = std::move(awaited.readout);
        f.load_shaders = load_shaders;
        f.notices = std::move(notices);
        f.late = std::move(late);
        f.app_evaluates = evaluates;
        f.program_entities = std::move(program_entities);
        c.frame_version = m.hex();
        c.frame = std::make_shared<const PageFrame>(std::move(f));
        c.identity = identity.h;
    }
    return {c.blueprint, c.frame, c.frame_version};
}

// The readers own the wait. The last disconnect releases the publication without
// a trip through the queue. No reader holds this lock during a write.
struct PageUpdates {
    std::mutex mutex;
    std::condition_variable changed;
    std::shared_ptr<const FrameSnapshot> latest;

    void publish(std::shared_ptr<const FrameSnapshot> frame) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            latest = std::move(frame);
        }
        changed.notify_all();
    }
};

void Session::Impl::end_page_updates() {
    if (auto updates = page_updates.lock()) updates->publish(nullptr);
    page_updates.reset();
}

namespace {

void list_sources(FrameCatalog& out, const Catalog& catalog, CatalogKind kind, const std::string& prefix = {}) {
    auto result = catalog.list({kind, prefix, CatalogSampleLimits::max_list});
    if (result.error) return;
    // A metric name starts with the decimal run ID and a slash. Keep the
    // palette's existing eight levels of subdivision for a truncated list.
    if (kind == CatalogKind::metric && result.truncated && prefix.size() < 8 &&
        (prefix.empty() || prefix.back() != '/')) {
        for (char digit : std::string("0123456789")) list_sources(out, catalog, kind, prefix + digit);
        if (!prefix.empty()) list_sources(out, catalog, kind, prefix + "/");
        return;
    }
    for (auto& entry : result.entries) out.entries.emplace(entry.id, std::move(entry));
}

}  // namespace

std::shared_ptr<const PreviewPage> Session::Impl::publish_preview(const ShownDocument& shown, const FrameGraph& graph) {
    const auto view = window_preview.lock();
    bool active = false;
    if (view && shown.doc && view->doc == shown.doc->id) {
        std::lock_guard<std::mutex> lock(doc_mutex);
        const auto it = previews.find(view->id);
        active = it != previews.end() && it->second.version == view && !it->second.conflict &&
                 preview_now() - it->second.used <= options.preview.idle;
    }
    if (!active) {
        preview_pages.reset();
        preview_inputs.reset();
        return {};
    }
    if (!preview_pages) preview_pages = std::make_shared<PageSnapshotCache>();
    auto document = preview_pages->doc;
    if (!document || view != preview_pages->preview.lock()) {
        auto draft = std::make_shared<Document>();
        draft->id = view->doc;
        draft->blueprint = view->shadow;
        draft->instrument_id = shown.doc->instrument_id;
        document = std::move(draft);
        preview_pages->preview = view;
    }
    const ShownDocument preview{document, &document->blueprint, document->instrument_id, working.get(), &working->open_history()};
    auto read = read_page(*preview_pages, preview, PageCursor{}, preview_inputs, &graph);
    if (published && published->preview && published->preview->page == read.frame) return published->preview;
    return std::make_shared<const PreviewPage>(PreviewPage{view->id, std::move(read.blueprint), std::move(read.frame)});
}

blueprint::SourceResolver FrameCatalog::resolver(std::shared_ptr<const FrameCatalog> sources) {
    return [sources = std::move(sources)](const std::string& id) -> std::optional<blueprint::ResolvedSource> {
        if (!sources) return std::nullopt;
        const auto it = sources->entries.find(id);
        if (it == sources->entries.end()) return std::nullopt;
        return FrameCatalog::source(it->second);
    };
}

std::shared_ptr<const FrameApprovals> Session::Impl::read_approvals() {
    auto list = registry->approval_snapshot();
    if (published && published->approvals->list == list) return published->approvals;
    auto next = std::make_shared<FrameApprovals>();
    next->list = std::move(list);
    for (const auto& p : next->list->pending) {
        auto& review = next->reviews[p.approval];
        const auto& inv = p.invocation;
        review.rules = offers_rules(inv);
        if (inv.name == "run.start" ||
            (inv.name.rfind("run.", 0) != 0 && inv.name != "intervene.set" && inv.name != "intervene.clear")) continue;
        const auto it = inv.args.find("run");
        const auto target = it != inv.args.end() && it->is_string() ? it->get<std::string>() : std::string();
        auto* runner = model_runner.load();
        if (!target.empty() && target != kUserRunId && runner) {
            for (const auto& run : runner->list())
                if (run.id == target) review.script = run.script;
        } else if (auto* run = run_control.load()) {
            review.script = run->state().script;
        }
    }
    std::map<std::string, PageApprovals> pages;
    for (const auto& p : next->list->pending) {
        const std::string& connection = p.invocation.connection;
        if (browser_owns_run_approval(p, connection))
            pages[connection].waiting.push_back({p.approval, p.invocation.name,
                                                 approval_card_text(p, nullptr, next->reviews.at(p.approval).script)});
    }
    for (const auto& [id, decision] : next->list->decisions)
        if (!decision.connection.empty()) pages[decision.connection].decided.emplace(id, decision.result);
    for (auto& [connection, approvals] : pages) {
        // An approval has one card and one answer, thus their IDs tell each change.
        Mix m;
        for (const auto& card : approvals.waiting) m.str(card.id);
        m.u64(approvals.waiting.size());
        for (const auto& [id, answer] : approvals.decided) m.str(id);
        approvals.version = m.hex();
        next->pages.emplace(connection, std::make_shared<const PageApprovals>(std::move(approvals)));
    }
    return next;
}

namespace {

bool same_graph(const FrameGraph& a, const FrameGraph& b) {
    // Neither program host has a change counter. Take its current sample on
    // every frame with an active program, including its last report.
    if (!a.programs.empty() || !b.programs.empty() || !a.draws.empty() || !b.draws.empty()) return false;
    if (a.last_step != b.last_step || a.latest != b.latest || a.evaluations || b.evaluations) return false;
    const auto& u = a.cursor;
    const auto& v = b.cursor;
    if (a.run != b.run || a.kept_steps != b.kept_steps ||
        u.step != v.step || u.first != v.first || u.latest != v.latest || u.live != v.live ||
        u.playing != v.playing || u.speed != v.speed) return false;
    return std::equal(a.sources.begin(), a.sources.end(), b.sources.begin(), b.sources.end(),
                      [](const KeptSource& x, const KeptSource& y) {
        return x.id == y.id && x.first == y.first && x.last == y.last && x.steps == y.steps &&
               x.requested == y.requested && x.bytes == y.bytes && x.note == y.note;
    });
}

}  // namespace

// The evaluations that the sources of one page name.
std::shared_ptr<const EvaluationFrame> Session::Impl::evaluations_of(const PageRead& page) {
    if (!page.blueprint) return nullptr;
    std::shared_ptr<EvaluationFrame> next;
    for (const auto& source : page.blueprint->resolved.sources) {
        const auto& id = source.evaluation_catalog;
        if (source.evaluation_role.empty() || id.empty()) continue;
        if (!next) next = std::make_shared<EvaluationFrame>();
        const auto [it, inserted] = next->lanes.try_emplace(id);
        if (!inserted) continue;
        auto& lane = it->second;
        lane.history = AcceptedEvaluations::snapshot(history, id);
        if (auto live = sources.get(CatalogKind::live)) lane.served = live->observed_tensor(id);
        if (id.rfind(kOwnedSingleEvalPrefix, 0) == 0)
            lane.route = evaluation_route(&sources, id.substr(kOwnedSingleEvalPrefix.size()));
    }
    if (!next) return nullptr;
    next->page = page.frame;
    next->epoch = history.epoch();
    return next;
}

std::shared_ptr<const FrameSnapshot> Session::Impl::publish_frame() {
    end_closed_windows();
    FrameGraph graph;
    graph.run = history.run();
    graph.sources = working->open_history().kept(&graph.latest);
    if (auto* host = program_host.load()) graph.programs = host->status();
    if (auto* draw = draw_host.load()) graph.draws = draw->status();
    const ShownDocument shown = shown_document();
    PageRead read;
    if (shown.blueprint) {
        if (!window->pages) window->pages = std::make_shared<PageSnapshotCache>();
        read = read_page(*window->pages, shown, PageCursor{}, window->inputs, &graph);
    } else {
        // No instrument shows. The frame and the panel forms of the last one go.
        window->leave();
    }
    std::map<std::string, PageRead> pages;
    for (const auto& [id, page] : browser_pages) {
        auto& [state, doc] = page;
        if (!state->pages) state->pages = std::make_shared<PageSnapshotCache>();
        auto shown_there = read_page(*state->pages, {doc, &doc->blueprint, doc->instrument_id, state.get(), &state->history},
                                     PageCursor{}, state->inputs, &graph);
        shown_there.evaluations = evaluations_of(shown_there);
        pages.emplace(id, std::move(shown_there));
    }
    EditorPage editor;
    if (shown.doc) {
        const auto& d = *shown.doc;
        if (d.staged) {
            if (!staged_pages) staged_pages = std::make_shared<PageSnapshotCache>();
            const ShownDocument draft{shown.doc, &d.blueprint, d.instrument_id, working.get(), &working->open_history()};
            auto staged = read_page(*staged_pages, draft, PageCursor{}, staged_inputs, &graph);
            editor.blueprint = std::move(staged.blueprint);
            editor.page = std::move(staged.frame);
        } else {
            editor.blueprint = read.blueprint;
            editor.page = read.frame;
        }
        auto& cache = d.staged ? staged_pages : window->pages;
        if (!cache->editor)
            cache->editor = std::make_shared<const OpenBlueprint>(OpenBlueprint{
                editor.blueprint->resolved, d.instrument_id, d.path, editor.blueprint->dirty, blueprint::to_toml(d.blueprint), d.id});
        editor.document = cache->editor;
    }
    if (!shown.doc || !shown.doc->staged) {
        staged_pages.reset();
        staged_inputs.reset();
    }
    const auto record_steps = [&](const CursorState& cursor, const KeptSteps& steps) {
        graph.cursor = cursor;
        graph.kept_steps = steps.size();
        if (!steps.empty()) graph.last_step = steps.back();
    };
    if (editor.page) {
        record_steps(editor.page->cursor, editor.page->kept_steps);
    } else {
        const CursorSteps now = history.cursor_steps();
        record_steps(now.cursor, now.kept);
    }
    graph.evaluations = evaluations_of(read);
    if (shown.doc) editor.evaluations = shown.doc->staged ? evaluations_of({editor.blueprint, editor.page, {}}) : graph.evaluations;
    PageRead local;
    if (auto selected = window_file.lock()) {
        if (!file) {
            file = std::make_shared<InstrumentState>("", history, ++parts);
            file->reset(*selected);
            file->pages = std::make_shared<PageSnapshotCache>();
            show_instruments();
        }
        auto doc = file->pages->doc;
        if (!doc) {
            auto opened = std::make_shared<Document>();
            opened->blueprint = *selected;
            doc = std::move(opened);
        }
        local = read_page(*file->pages, {doc, &doc->blueprint, {}, file.get(), &file->history}, PageCursor{}, file->inputs, &graph);
    } else {
        close_window_file();
    }
    auto tray = events->job_snapshot();
    auto approvals = read_approvals();
    auto permissions = read_permissions();
    auto preview = publish_preview(shown, graph);
    auto past = published ? published->history : nullptr;
    auto current = registry->history_snapshot();
    if (!past || &past->undo_stack() != &current.undo_stack())
        past = std::make_shared<const CommandHistory>(std::move(current));
    const bool moving = jobs->holder(ResourceClaims{}.with(Resource::history, ClaimMode::shared)).has_value();
    auto palette = published ? published->catalog : nullptr;
    const auto revision = read.frame ? read.frame->catalog_revision : catalog->revision();
    if (!palette || palette->revision != revision) {
        auto next = std::make_shared<FrameCatalog>();
        next->revision = revision;
        for (auto kind : {CatalogKind::table, CatalogKind::tensor, CatalogKind::live,
                          CatalogKind::feed, CatalogKind::metric, CatalogKind::run})
            list_sources(*next, *catalog, kind);
        palette = std::move(next);
    }
    const std::uint64_t journal_seq = journal ? journal->last_seq() : 0;
    const auto same_pages = [&] {
        return std::equal(pages.begin(), pages.end(), published->pages.begin(), published->pages.end(),
                          [](const auto& a, const auto& b) {
            return a.first == b.first && a.second.blueprint == b.second.blueprint && a.second.frame == b.second.frame;
        });
    };
    // An evaluation can change with no change of its page.
    const bool evaluates = std::any_of(pages.begin(), pages.end(), [](const auto& p) { return p.second.evaluations != nullptr; });
    const std::uint64_t completed = queue->completed();
    const auto ink = read.blueprint ? ink_of(read.blueprint->instrument) : nullptr;
    if (published && same_pages() && !evaluates && published->project == page_project && published->ink == ink &&
        published->stroke_inputs == stroke_inputs && published->file.frame == local.frame && published->jobs == tray && published->approvals == approvals &&
        published->permissions == permissions && published->preview == preview &&
        published->editor.document == editor.document && published->editor.page == editor.page &&
        !published->editor.evaluations && !editor.evaluations &&
        published->history == past && published->history_job_open == moving &&
        published->catalog == palette && published->blueprint == read.blueprint && published->page == read.frame &&
        published->journal_seq == journal_seq && published->completed == completed && same_graph(*published->graph, graph))
        return published;
    auto next = std::make_shared<FrameSnapshot>();
    next->sequence = published ? published->sequence + 1 : 1;
    next->journal_seq = journal_seq;
    next->completed = completed;
    next->edit_version = published && published->editor.document == editor.document ? published->edit_version : next->sequence;
    next->editor = std::move(editor);
    next->file = std::move(local);
    next->permissions = std::move(permissions);
    next->approvals = std::move(approvals);
    next->jobs = std::move(tray);
    next->graph = std::make_shared<const FrameGraph>(std::move(graph));
    next->preview = std::move(preview);
    next->history = std::move(past);
    next->history_job_open = moving;
    next->catalog = std::move(palette);
    next->blueprint = std::move(read.blueprint);
    next->page = std::move(read.frame);
    next->frame_version = std::move(read.frame_version);
    const bool pages_changed = !published || published->page != next->page || !same_pages();
    next->pages = std::move(pages);
    next->project = page_project;
    next->tabs_version = page_tabs_version;
    next->ink = ink;
    if (ink) next->ink_version = page_ink_version;
    next->stroke_inputs = stroke_inputs;
    if (pages_changed || published->project != next->project || published->approvals != next->approvals ||
        published->ink != ink || published->completed != completed)
        if (auto updates = page_updates.lock()) updates->publish(next);
    published = std::move(next);
    return published;
}

namespace {

struct PageRequest {
    std::string workspace, wanted, connection, known_blueprint, known_frame;
    PageAudience audience;
    std::optional<std::uint64_t> known_completed;
    std::optional<std::string> known_tabs, known_ink;
    // The version of the project and of the cards of this browser session, empty before the app listed the project.
    std::string project_version(const std::string& tabs, const FrameApprovals& approvals) const {
        const auto cards = approvals.page(connection);
        if (!cards || tabs.empty()) return tabs;
        Mix m;
        m.str(tabs);
        m.str(cards->version);
        return m.hex();
    }
    // The parts of an answer that do not belong to its frame. This is the check of the rights to the project: its
    // instruments, its name and the permissions of its agents are for the person alone, and no part of a viewer link. A
    // card is for the browser session that asked for its run. The ink is for the person too, because a viewer sees the
    // drawing that the shown result belongs to.
    PageSnapshot head(std::uint64_t completed, std::shared_ptr<const PageProject> project, const std::string& tabs,
                      const FrameApprovals& approvals, std::shared_ptr<const PageInk> ink, const std::string& ink_version) const {
        PageSnapshot out;
        out.completed = completed;
        if (audience == PageAudience::viewer) return out;
        out.tabs_version = project_version(tabs, approvals);
        if (known_tabs != out.tabs_version) {
            out.project = std::move(project);
            out.approvals = approvals.page(connection);
        }
        if (!shows(ink.get())) return out;
        out.ink_version = ink_version;
        if (known_ink != ink_version) out.ink = std::move(ink);
        return out;
    }
    PageSnapshot head(const FrameSnapshot& frame) const {
        return head(frame.completed, frame.project, frame.tabs_version, *frame.approvals, frame.ink, frame.ink_version);
    }
    bool shows(const PageInk* ink) const { return ink && (wanted.empty() || wanted == ink->instrument); }
    // `shown`: a window shows the instrument, thus the answer has its values, its steps and the run.
    CommandOutput answer(const PageRead& read, bool shown, PageSnapshot head) const;
};

CommandOutput PageRequest::answer(const PageRead& read, bool shown, PageSnapshot snap) const {
    snap.instrument = wanted;
    if (!read.blueprint) return CommandOutput::ok(page_snapshot_json(snap));
    snap.displayed = shown;
    snap.instrument = read.blueprint->instrument;
    const PageBlueprint& pb = *read.blueprint;
    snap.blueprint_version = pb.version;
    if (pb.has_workspace_pins || known_blueprint != pb.version) snap.blueprint_text = pb.text;
    snap.frame_version = read.frame_version;
    const bool has_resources = !read.frame->resources.empty();
    // The writer adds the resources and the kept values to the version, thus only a frame without
    // them is known by this version alone.
    const bool known = !has_resources && read.frame->kept_values.empty() && known_frame == snap.frame_version;
    if (known && !snap.blueprint_text) return CommandOutput::ok(page_snapshot_json(snap));
    std::shared_ptr<const blueprint::Blueprint> pinned_blueprint;
    if (pb.has_workspace_pins || has_resources) pinned_blueprint = pb.blueprint;
    CommandOutput out = CommandOutput::ok(json::object());
    // Readers share the publication. Only the writer selects the fields of the caller.
    out.deferred = std::make_shared<PageSnapshotWrite>(std::move(snap), known ? nullptr : read.frame, workspace,
                                                       std::move(pinned_blueprint), known_blueprint, known_frame, audience);
    return out;
}

// Pin the first publication in queue order. If the client already has that version,
// wait for another frame of its instrument. Resource visibility and kept tensors affect the wire version
// only after the encoder checks the pinned programs and reads the tensor bytes.
// A client that states its known_completed also gets an answer after each later command, with no
// frame part when the page is equal. Thus a command that changes nothing also ends the wait of its window.
// In the same way, a window of the person that states its known_tabs or its known_ink gets each later project, each later
// card and each later ink.
class PageFollow final : public DeferredResult {
public:
    PageFollow(PageRequest request, std::shared_ptr<PageUpdates> updates, std::shared_ptr<const FrameSnapshot> first,
               std::shared_ptr<std::atomic<bool>> closed)
        : request_(std::move(request)), updates_(std::move(updates)), first_(std::move(first)), closed_(std::move(closed)) {}

    // The last holder is the connection of the request, or the writer of its answer.
    ~PageFollow() override {
        if (!answered_) *closed_ = true;
    }

    bool ready() const override {
        std::lock_guard<std::mutex> lock(updates_->mutex);
        return available();
    }

    void cancel() const override {
        {
            std::lock_guard<std::mutex> lock(updates_->mutex);
            cancelled_ = true;
        }
        updates_->changed.notify_all();
    }

    std::optional<json> try_write(Error& error) const override {
        std::shared_ptr<const FrameSnapshot> frame;
        PageRead read;
        bool same = false;
        {
            std::lock_guard<std::mutex> lock(updates_->mutex);
            if (!available()) return std::nullopt;
            if (cancelled_ || !updates_->latest) {
                error = Error(caliper_codes::kCommandShutdown, "The session or connection closed before the frame changed.");
                return json();
            }
            frame = first_ ? std::exchange(first_, nullptr) : updates_->latest;
            read = frame->page_of(request_.wanted);
            same = seen_ && read.frame == seen_;
        }
        const bool later = later_command(*frame) || later_tabs(*frame) || later_ink(*frame);
        if (same) {
            if (!later) return std::nullopt;
            PageSnapshot snap = request_.head(*frame);
            snap.instrument = read.blueprint->instrument;
            snap.displayed = true;
            snap.blueprint_version = seen_blueprint_;
            snap.frame_version = request_.known_frame;
            answered_ = true;
            return page_snapshot_json(snap);
        }
        auto answer = request_.answer(read, true, request_.head(*frame));
        json value = answer.deferred ? answer.deferred->write(error) : std::move(answer.result);
        if (error || later || value.at("frame_version") != request_.known_frame) {
            answered_ = true;
            return value;
        }
        std::lock_guard<std::mutex> lock(updates_->mutex);
        seen_ = std::move(read.frame);
        seen_blueprint_ = value.at("blueprint_version").get<std::string>();
        return std::nullopt;
    }

    json write(Error& error) const override {
        for (;;) {
            if (auto result = try_write(error)) return std::move(*result);
            std::unique_lock<std::mutex> lock(updates_->mutex);
            updates_->changed.wait(lock, [this] { return available(); });
        }
    }

private:
    bool available() const {
        return cancelled_ || !updates_->latest || first_ || updates_->latest->page_of(request_.wanted).frame != seen_ ||
               later_command(*updates_->latest) || later_tabs(*updates_->latest) || later_ink(*updates_->latest);
    }
    bool later_command(const FrameSnapshot& frame) const {
        return request_.known_completed && frame.completed > *request_.known_completed;
    }
    bool later_tabs(const FrameSnapshot& frame) const {
        return request_.audience == PageAudience::person && request_.known_tabs &&
               request_.project_version(frame.tabs_version, *frame.approvals) != *request_.known_tabs;
    }
    bool later_ink(const FrameSnapshot& frame) const {
        return request_.audience == PageAudience::person && request_.known_ink &&
               (request_.shows(frame.ink.get()) ? frame.ink_version : std::string()) != *request_.known_ink;
    }

    const PageRequest request_;
    const std::shared_ptr<PageUpdates> updates_;
    mutable std::shared_ptr<const FrameSnapshot> first_;
    mutable std::shared_ptr<const PageFrame> seen_;   // The client has this page.
    mutable std::string seen_blueprint_;   // The version of its blueprint. The writer adds the workspace pieces to it.
    const std::shared_ptr<std::atomic<bool>> closed_;
    mutable bool cancelled_ = false;
    mutable std::atomic<bool> answered_{false};
};

}  // namespace

CommandOutput Session::Impl::page_snapshot(const CommandContext& ctx) {
    const json& args = ctx.invocation.args;
    const std::string wanted = str_arg(args, "instrument");
    const bool person = ctx.invocation.origin == CommandOrigin::ui;
    const auto audience = person ? PageAudience::person : PageAudience::viewer;
    PageRequest request{workspace, wanted, ctx.invocation.connection, str_arg(args, "known_blueprint"),
                        str_arg(args, "known_frame"), audience, {}, {}, {}};
    if (const auto known = args.find("known_completed"); known != args.end()) request.known_completed = known->get<std::uint64_t>();
    if (const auto known = args.find("known_tabs"); known != args.end()) request.known_tabs = known->get<std::string>();
    if (const auto known = args.find("known_ink"); known != args.end()) request.known_ink = known->get<std::string>();
    const auto closed = std::make_shared<std::atomic<bool>>(false);
    const auto head = [&] {
        const auto shown = shown_page({});
        return request.head(queue->completed(), page_project, page_tabs_version, *read_approvals(),
                            shown.blueprint ? ink_of(shown.instrument.value_or("")) : nullptr, page_ink_version);
    };

    // Only the browser session has windows. A shown instrument runs its programs in the script, thus a
    // window of a viewer link would be a new right.
    if (const std::string name = str_arg(args, "window"); person && !name.empty() && !ctx.invocation.connection.empty()) {
        std::shared_ptr<const Document> saved;
        if (!shown_page(wanted).blueprint && !wanted.empty())
            if (Error e = load_saved(wanted, &saved)) return CommandOutput::fail(e);
        BrowserWindow& browser = browser_windows[{ctx.invocation.connection, name}];
        const bool selects = browser.instrument != wanted;
        browser = {wanted, closed};
        // A page that has nothing yet gets the file as it is now, also after a change outside the session.
        const bool loads = request.known_blueprint.empty() && !wanted.empty();
        saved_files_changed = saved_files_changed || loads;
        if (selects || saved || loads) reset_instruments();
    }

    PageCursor page;
    if (const auto requested_step = args.find("cursor_step"); requested_step != args.end()) {
        page.own = requested_step->is_null() || requested_step->is_number_integer();
        if (requested_step->is_number_integer()) page.step = requested_step->get<std::int64_t>();
    }
    const ShownDocument shown = shown_page(wanted);
    if (!shown.blueprint) {
        if (wanted.empty()) return request.answer({}, false, head());
        if (Error e = load_saved(wanted, &saved_doc)) return CommandOutput::fail(e);
        if (!saved_pages) saved_pages = std::make_shared<PageSnapshotCache>();
        const ShownDocument saved{saved_doc, &saved_doc->blueprint, wanted};
        return request.answer(read_page(*saved_pages, saved, page, saved_inputs), false, head());
    }
    if (page.own) {
        // A page with its own cursor shows another frame than a window of the person.
        auto& own = shown.state->own_pages;
        if (!own) own = std::make_shared<PageSnapshotCache>();
        return request.answer(read_page(*own, shown, page, shown.state->inputs), true, head());
    }
    // The snapshot that the window draws, brought up to this place in the queue order.
    const std::shared_ptr<const FrameSnapshot> snapshot = publish_frame();
    if (!args.value("follow", false) || request.known_frame.empty()) return request.answer(snapshot->page_of(wanted), true, request.head(*snapshot));
    auto updates = page_updates.lock();
    if (!updates) {
        updates = std::make_shared<PageUpdates>();
        updates->latest = published;
        page_updates = updates;
    }
    CommandOutput out = CommandOutput::ok(json::object());
    out.deferred = std::make_shared<PageFollow>(request, std::move(updates), snapshot, closed);
    return out;
}

void Session::keep_browser_windows(const std::string& connection) {
    impl_->queue->check_sequence();
    auto& windows = impl_->browser_windows;
    bool ended = false;
    for (auto it = windows.begin(); it != windows.end();) {
        const bool keep = it->first.first == connection;
        it = keep ? std::next(it) : windows.erase(it);
        ended = ended || !keep;
    }
    if (ended) impl_->reset_instruments();
    if (impl_->stroke_connection != connection) {
        // The pages of the browser session that ended draw no more. Their ink stays.
        impl_->close_page_strokes();
        impl_->page_strokes.clear();
        impl_->stroke_connection = connection;
    }
}

bool Session::has_browser_window() const {
    impl_->queue->check_sequence();
    return !impl_->browser_windows.empty();
}

}  // namespace caliper_builder
