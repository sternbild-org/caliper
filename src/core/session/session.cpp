// session.cpp: Session lifecycle, shared Impl helpers, command binding, host
// bridges, and journal replay. Domain command groups live in
// session_catalog.cpp, session_blueprint.cpp, session_preview.cpp, and
// session_permissions.cpp.
#include "protocol/caliper_codes.gen.h"
#include <core/command_keys.gen.h>
#include "core/events_gen.h"
#include "core/blueprint/luau_checks.h"
#include "core/jobs/job_control.h"
#include "core/session/session_internal.h"
#include "core/session/piece_usage.h"
#include "core/session/run_control.h"
#include "core/workspace/workspace_files.h"

#include <core/session/evaluation_scope.h>

#include <algorithm>
#include <cctype>
#include <exception>

namespace caliper_builder {

namespace {

namespace fs = std::filesystem;
using nlohmann::json;
using namespace session_detail;
using namespace session_internal;

}  // namespace

CommandOutput SessionHost::check_blueprint(const blueprint::Blueprint&, const std::vector<PanelData>&, int, int) {
    return fail(caliper_codes::kCommandNotAvailable,
                "blueprint.check needs the blueprint runtime, which is not available on this host.");
}

CommandOutput SessionHost::check_blueprint(const blueprint::Blueprint& blueprint, const std::vector<PanelData>& panels,
                                           int width, int height, const BlueprintCheckOptions& options) {
    (void)options;
    return check_blueprint(blueprint, panels, width, height);
}

CommandOutput SessionHost::app_detach(const std::string&) {
    return fail(caliper_codes::kCommandNotAvailable, "This host has no live attachment.");
}

CommandOutput SessionHost::app_open_tab(const std::string&) {
    return fail(caliper_codes::kCommandNotAvailable, "This host has no tab.");
}

CommandOutput SessionHost::app_decide_save(const std::string&, SaveAnswer) {
    return fail(caliper_codes::kCommandNotAvailable, "This host asks no question.");
}

CommandOutput SessionHost::app_stop_instrument(const std::string&) {
    return fail(caliper_codes::kCommandNotAvailable, "This host has no instrument process.");
}

const std::vector<std::string>& session_host_commands() {
    static const std::vector<std::string> names = {"app.info",      "app.instruments", "app.launch", "app.detach", "app.stop_instrument", "panel.render",
                                                   "app.open_tab", "app.decide_save",
                                                   "blueprint.check", "capture.frame", "camera.get",   "camera.set"};
    return names;
}

// ---- shared helpers --------------------------------------------------------

std::shared_ptr<SessionHost> Session::Impl::current_host() const {
    std::lock_guard<std::mutex> lock(host_mutex);
    return host;
}

blueprint::ResolvedSource FrameCatalog::source(const CatalogEntry& e) {
    blueprint::ResolvedSource r;
    r.kind = catalog_kind_name(e.kind);
    if (e.columns) {
        r.columns.emplace();
        for (const auto& c : *e.columns) r.columns->push_back({c.name, c.type});
    }
    if (e.dtype) r.dtype = catalog_dtype_name(*e.dtype);
    r.shape = e.shape;
    r.wire = e.wire;
    return r;
}

blueprint::SourceResolver Session::Impl::resolver(const std::string& instrument) const {
    const Catalog* cat = catalog.get();
    blueprint::Blueprint reader;
    {
        std::lock_guard<std::mutex> lock(script_programs_mutex);
        const auto names = script_programs.find(instrument.empty() ? open_state_key : instrument);
        if (names != script_programs.end()) reader.script_ids = names->second.ids;
    }
    return [cat, reader = std::move(reader)](const std::string& id) -> std::optional<blueprint::ResolvedSource> {
        blueprint::Source source;
        source.catalog = id;
        CatalogDescribeResult d = cat->describe(reader.read_catalog(source));
        if (d.error || !d.entry) return std::nullopt;
        return FrameCatalog::source(*d.entry);
    };
}

std::string Session::Impl::rel(const fs::path& p) const {
    const std::string c = p.u8string();
    if (path_within(c, workspace) && c.size() > workspace.size())
        return fs::u8path(c.substr(workspace.size() + 1)).generic_u8string();
    return p.generic_u8string();
}

fs::path Session::Impl::ws() const { return fs::u8path(workspace); }

std::string Session::Impl::blueprint_label() const {
    if (doc && doc->path) return *doc->path;
    if (doc && doc->instrument_id) return *doc->instrument_id + ".blueprint.toml";
    return "blueprint.toml";
}

// Reads, parses and validates a blueprint file given relative to the workspace.
LoadedBlueprint Session::Impl::load_blueprint_file(const std::string& rel_path, const blueprint::SourceResolver& res,
                                                   std::string* raw_digest) const {
    LoadedBlueprint out;
    const fs::path p = fs::u8path(rel_path);
    bool dotdot = false;
    for (const auto& part : p) dotdot = dotdot || part == "..";
    if (rel_path.empty() || p.is_absolute() || p.has_root_name() || p.has_root_directory() || dotdot) {
        out.error = Error(caliper_codes::kBlueprintPathRefused,
                          "A blueprint path is relative to the workspace and has no .. segment.", "args.path");
        return out;
    }
    std::error_code ec;
    const fs::path canonical = fs::canonical(ws() / p, ec);
    if (ec || !fs::is_regular_file(canonical, ec)) {
        out.error = Error(caliper_codes::kBlueprintNotFound, "The workspace has no blueprint file " + rel_path + ".",
                          "args.path");
        return out;
    }
    if (!path_within(canonical.u8string(), workspace)) {
        out.error =
            Error(caliper_codes::kBlueprintPathRefused, "The blueprint file lies outside the workspace.", "args.path");
        return out;
    }
    std::string text;
    const auto normalized = p.lexically_normal();
    const Error read_error = *normalized.begin() == "instruments"
        ? read_workspace_file(ws(), ws() / normalized, blueprint::limits::kTextBytes, text, caliper_codes::kBlueprintTooLarge)
        : read_file_bounded(canonical.u8string(), blueprint::limits::kTextBytes, &text, caliper_codes::kBlueprintTooLarge);
    if (const Error& e = read_error) {
        out.error = e.code == caliper_codes::kSessionIo
                        ? Error(caliper_codes::kBlueprintNotFound, "The blueprint file could not be read.", "args.path")
                        : e;
        return out;
    }
    BlueprintTextCheck checked = check_blueprint_text(checks, text, res);
    if (checked.error) {
        out.error = checked.error;
        return out;
    }
    if (raw_digest) *raw_digest = command_sha256_hex(text);
    out.blueprint = std::move(checked.blueprint);
    out.diagnostics = std::move(checked.diagnostics);
    out.path = rel(canonical);
    // Associate with a workspace instrument when out.path is instruments/<stem>/<file>
    // and instruments/<stem>/<stem>.caliper.toml is a valid blueprint manifest naming <file>.
    constexpr std::string_view kInstrumentsPrefix = "instruments/";
    if (out.path.rfind(kInstrumentsPrefix, 0) == 0) {
        const std::string_view rest = std::string_view(out.path).substr(kInstrumentsPrefix.size());
        const std::size_t slash = rest.find('/');
        if (slash != std::string_view::npos && rest.find('/', slash + 1) == std::string_view::npos) {
            const std::string stem(rest.substr(0, slash));
            const std::string file(rest.substr(slash + 1));
            if (valid_id(stem) && plain_file_name(file)) {
                const fs::path manifest = ws() / "instruments" / fs::u8path(stem) / fs::u8path(stem + ".caliper.toml");
                std::error_code mec;
                if (fs::is_regular_file(fs::symlink_status(manifest, mec))) {
                    const ManifestInfo m = read_manifest(ws(), manifest);
                    if (!m.error && m.kind == "blueprint" && m.blueprint == file) {
                        out.instrument_id = stem;
                        out.manifest_name = m.name;
                    }
                }
            }
        }
    }
    return out;
}

// The blueprint of a saved instrument, by its folder id.
LoadedBlueprint Session::Impl::load_instrument(const std::string& id, const blueprint::SourceResolver& res) const {
    LoadedBlueprint out;
    const fs::path folder = ws() / "instruments" / fs::u8path(id);
    const fs::path manifest = folder / fs::u8path(id + ".caliper.toml");
    std::error_code ec;
    if (!valid_id(id) || check_instrument_folder(ws(), id) || !fs::is_regular_file(fs::symlink_status(manifest, ec))) {
        out.error = Error(caliper_codes::kInstrumentNotFound,
                          "The workspace has no instrument " + id + "; instrument.list shows the saved ones.",
                          "args.id");
        return out;
    }
    ManifestInfo m = read_manifest(ws(), manifest);
    if (m.error) {
        out.error = m.error;
        out.error.where = "args.id";
        return out;
    }
    if (m.kind != "blueprint" || !plain_file_name(m.blueprint)) {
        out.error = Error(caliper_codes::kInstrumentNotBlueprint,
                          "The instrument " + id + " is not written as a blueprint, so it cannot be edited here.",
                          "args.id");
        return out;
    }
    LoadedBlueprint loaded = load_blueprint_file(rel(folder / fs::u8path(m.blueprint)), res);
    if (!loaded.error) {
        loaded.instrument_id = id;
        loaded.manifest_name = m.name;
    }
    return loaded;
}

// The event `refused` of each program whose pinned piece is missing from
// its source or has another hash, or whose pin has no hash, when a blueprint
// opens (design/programmable-graphics.md, Status and Events). The blueprint
// opens all the same, and the host never pins another version on its own.
void Session::Impl::refuse_unresolved_pins(const blueprint::Blueprint& s) {
    for (const blueprint::Program& p : s.programs) {
        if (!p.piece) continue;
        const FoundPiece f = resolve_blueprint_pin(PieceLibrary::builtin(), workspace, s, *p.piece);
        if (!f.error) continue;
        ProgramStatus st;
        st.id = p.id;
        st.kind = "piece";
        st.state = "refused";
        st.panel = p.panel.value_or("");
        st.error = ProgramError{f.error.code, f.error.message, 0, 0};
        push_program_event(*events, st, "refused");
    }
}

bool Session::Impl::instrument_saved(const fs::path& root, const std::string& id) {
    if (!valid_id(id)) return false;
    std::error_code ec;
    const fs::path folder = root / "instruments" / fs::u8path(id);
    if (check_instrument_folder(root, id)) return false;
    return fs::exists(fs::symlink_status(folder / fs::u8path(id + ".caliper.toml"), ec)) ||
           fs::exists(fs::symlink_status(folder / fs::u8path(id + ".blueprint.toml"), ec));
}

std::string Session::Impl::default_save_id(const fs::path& root, const Document& d) {
    if (d.instrument_id) return *d.instrument_id;
    const std::string id = session_detail::title_save_id(d.blueprint.instrument.title.value_or(""));
    if (!instrument_saved(root, id)) return id;
    // The base occupies the first name. The instrument ID grammar allows 64 bytes.
    for (int n = 2;; ++n) {
        const std::string suffix = "-" + std::to_string(n);
        std::string base = id;
        if (base.size() + suffix.size() > 64) base.resize(64 - suffix.size());
        const std::string candidate = base + suffix;
        if (!instrument_saved(root, candidate)) return candidate;
    }
}

// ---- the app's commands ----------------------------------------------------

PanelData Session::Impl::render_data(blueprint::Blueprint& s, const std::string& id) {
    // A resolve error goes to the host with the data, which draws it as the
    // panel's state ("Source offline", "Missing column"), as the app shows it.
    const ShownValues shown(*working, s);
    const ChainContext chain = chain_context(working->open_history(), shown);
    PanelData data = resolve_panel(s, id, *store, options.resolve, &sources, &chain);
    // The panel as it draws now: its option references applied.
    for (blueprint::Panel& p : s.panels)
        if (p.id == id) p = panel_with_values(p, &chain);
    return data;
}

std::optional<Session::StagedScene> Session::staged_scene(const std::string& panel) {
    std::shared_ptr<const Document> document;
    {
        std::lock_guard<std::mutex> lock(impl_->doc_mutex);
        document = impl_->doc;
    }
    if (!document || !document->staged || !document->blueprint.find_panel(panel)) return std::nullopt;
    auto s = impl_->evaluation_blueprint(document->blueprint, document->instrument_id, document->id);
    StagedScene scene;
    scene.document_id = document->id;
    scene.data = impl_->render_data(s, panel);
    scene.data.staged_orbit = document->staged_orbit(panel);
    scene.panel = *s.find_panel(panel);
    return scene;
}

bool Session::set_staged_orbit(std::uint64_t document_id, const std::string& panel, blueprint::SavedView orbit) {
    std::lock_guard<std::mutex> lock(impl_->doc_mutex);
    if (!impl_->doc || !impl_->doc->staged || impl_->doc->id != document_id) return false;
    impl_->edit_document();
    impl_->doc->staged_orbits[panel] = std::move(orbit);
    return true;
}

CommandOutput Session::Impl::panel_render(const CommandContext& ctx) {
    std::shared_ptr<SessionHost> h = current_host();
    if (!h) return fail(caliper_codes::kCommandNotBound, "panel.render needs the app.");
    const std::string id = str_arg(ctx.invocation.args, cmd::PanelRenderArgs::kId);
    blueprint::Blueprint s;
    std::optional<blueprint::SavedView> orbit;
    std::uint64_t document = 0;
    bool private_view = false;
    {
        std::lock_guard<std::mutex> lock(doc_mutex);
        if (!doc) return no_open_blueprint();
        document = doc->id;
        private_view = doc->staged || !ctx.invocation.preview.empty();
        s = doc->blueprint;
        if (!ctx.invocation.preview.empty()) {
            const Preview* p = nullptr;
            if (Error e = use_preview(ctx.invocation.preview, "preview", &p)) return CommandOutput::fail(e);
            s = p->shadow;
        } else {
            orbit = doc->staged_orbit(id);
        }
        s = evaluation_blueprint(std::move(s), doc->instrument_id, doc->id);
    }
    if (!s.find_panel(id))
        return fail(caliper_codes::kPanelNotFound,
                    std::string("The ") + (ctx.invocation.preview.empty() ? "open blueprint" : "preview") +
                        " has no panel " + id + ".",
                    "args.id");
    PanelData data = render_data(s, id);
    data.staged_orbit = std::move(orbit);
    data.render_document = document;
    data.private_view = private_view;
    return h->render_panel(s, data, static_cast<int>(int_arg(ctx.invocation.args, cmd::PanelRenderArgs::kWidth, kPanelRenderWidth)),
                           static_cast<int>(int_arg(ctx.invocation.args, cmd::PanelRenderArgs::kHeight, kPanelRenderHeight)));
}

CommandOutput Session::Impl::run_cmd(const CommandContext& ctx) {
    const auto& inv = ctx.invocation;
    auto* control = run_control.load();
    if (inv.control_attachment && (!control || control->control_session() != *inv.control_attachment))
        return fail(kRunNotAttached, "The script changed before the control reached the session.");
    auto out = run_command(ctx, control, model_runner.load());
    if (out.error || inv.parameter_drag || !is_run_control(inv.name)) return out;

    // Every client sees the same accepted request. The producer's events
    // report the actual state change at its checkpoint.
    const bool parameter = inv.name == "run.set_param";
    const bool action = inv.name == "run.action";
    const std::string bind = parameter ? "param:" + inv.args.at("name").get<std::string>()
                           : action ? "action:" + inv.args.at("name").get<std::string>() : "run:pause";
    Event e;
    e.kind = EventKind::control;
    e.origin = command_origin_name(inv.origin);
    e.panel = inv.source_panel.empty() ? bind : inv.source_panel;
    e.fields = json{{event_field::kControl, e.panel}, {event_field::kBind, bind},
                    {event_field::kValue, parameter ? out.result.at("value") : action ? json(true) : inv.args.at("op")}};
    events->push(std::move(e));
    return out;
}

CommandOutput Session::Impl::runner_cmd(const CommandContext& ctx) {
    const bool approved = ctx.approved_review || ctx.allowed_by == "allow_all";
    return runner_command(ctx, model_runner.load(), workspace, approved);
}

CommandOutput Session::Impl::events_wait(const CommandContext& ctx) { return events_wait_command(ctx, *events); }

// A page of chat.get holds as much JSON as a page of data.query.
CommandOutput Session::Impl::chat_cmd(const CommandContext& ctx) {
    return chat_command(ctx, chat_control.load(), kMaxQueryJson);
}

blueprint::Blueprint Session::Impl::open_copy() const {
    std::lock_guard<std::mutex> lock(doc_mutex);
    return doc ? doc->blueprint : blueprint::Blueprint{};
}

CommandOutput Session::Impl::piece_cmd(const CommandContext& ctx) {
    const auto& args = ctx.invocation.args;
    if (ctx.descriptor.job == JobUse::always) {
        // The registry owns history on the drain. The worker reads a copy of
        // the open document and checks saved pins under the workspace lock.
        auto gather = [](const DrainToken&, Impl& owner, const CommandContext& request) {
            const auto& inv = request.invocation;
            const bool retained = inv.name == "piece.remove" &&
                owner.history_pins_piece(inv.args.at("name").get<std::string>(), inv.args.at("version").get<std::uint32_t>());
            return std::make_tuple(inv, request.descriptor, owner.open_copy(), owner.workspace, retained, owner.checks);
        };
        return jobs->prepare(*ctx.drain, ctx, gather, [](auto values, JobControl& control) -> CommandJobs::Reply {
            auto [inv, descriptor, draft, root, pinned, checks] = std::move(values);
            return piece_command(checks, {inv, descriptor}, draft, root, PieceLibrary::builtin(), pinned, &control);
        });
    }
    update_moved_pins = false;
    if (ctx.invocation.name != "piece.update" || !args.contains("base_version"))
        return piece_command(checks, ctx, open_copy(), workspace);

    std::lock_guard<std::mutex> lock(doc_mutex);
    const std::optional<Reviewed> shown = take_reviewed(ctx.invocation);
    PieceEdit e = plan_piece_update(checks, workspace, PieceLibrary::builtin(),
                                    doc ? doc->blueprint : blueprint::Blueprint{}, args, resolver());
    if (shown)
        if (Error changed = reviewed_conflict(*shown, e.error, e.after)) return CommandOutput::fail(changed);
    if (!e.error) e.error = write_piece_edit(workspace, e);
    if (e.error) return CommandOutput::fail(e.error);
    auto out = CommandOutput::ok(std::move(e.result));
    update_moved_pins = doc && e.after != doc->blueprint;
    if (update_moved_pins) out.undo = change_blueprint(std::move(e.after), false);
    return out;
}

// piece.save writes the inline piece to the workspace and installs the
// blueprint without it, its programs pinned to the copy, as one undo step.
CommandOutput Session::Impl::piece_save(const CommandContext& ctx) {
    std::lock_guard<std::mutex> lock(doc_mutex);
    const bool dry = bool_arg(ctx.invocation.args, "dry_run", false);
    auto quiet = [dry](CommandOutput out) {
        out.no_effect = dry || out.error;
        return out;
    };
    if (!doc) return quiet(no_open_blueprint());
    const std::optional<Reviewed> shown = dry ? std::nullopt : take_reviewed(ctx.invocation);
    PieceEdit saved = plan_piece_save(checks, workspace, doc->blueprint, ctx.invocation.args);
    if (shown)
        if (Error changed = reviewed_conflict(*shown, saved.error, saved.after)) return CommandOutput::fail(changed);
    if (!saved.error && !dry) saved.error = write_piece_edit(workspace, saved);
    if (saved.error) return quiet(CommandOutput::fail(saved.error));
    saved.result[cmd::PieceSaveResult::kApplied] = !dry;
    if (dry || saved.after == doc->blueprint) return CommandOutput::unchanged(std::move(saved.result));
    return CommandOutput::ok(std::move(saved.result), change_blueprint(std::move(saved.after), false));
}

CommandOutput Session::Impl::resource_cmd(const CommandContext& ctx) {
    return resource_command(ctx, open_copy(), working->open_history());
}

CommandOutput Session::Impl::program_cmd(const CommandContext& ctx) {
    blueprint::Blueprint open;
    {
        std::lock_guard<std::mutex> lock(doc_mutex);
        if (doc) open = doc->blueprint;
    }
    return program_command(ctx, open, program_host.load(), draw_host.load(), workspace);
}

Error Session::Impl::command_target(const std::string& instrument, CommandTarget* out) {
    {
        std::lock_guard<std::mutex> lock(doc_mutex);
        if (instrument.empty() || (doc && doc->instrument_id == instrument)) {
            if (doc) {
                out->instrument = doc->instrument_id;
                out->blueprint = doc->blueprint;
                out->document = doc->id;
            }
            out->state = working;
            out->history = &working->open_history();
            out->shown = true;
            return {};
        }
    }
    out->shown = shown_page(instrument).blueprint != nullptr;
    std::shared_ptr<const Document> saved;
    if (!out->shown)
        if (Error e = load_saved(instrument, &saved)) return e;
    out->state = instrument_state(instrument);
    if (saved) {
        const auto now = evaluation_blueprint(saved->blueprint, instrument, saved->id);
        if (!out->state->is_for(now)) out->state->reset(now);
    }
    out->instrument = instrument;
    out->blueprint = out->state->blueprint;
    out->history = &out->state->history;
    return {};
}

namespace {

// The IDs of panels, states and controls are unique only inside one instrument, thus each of their events
// names it.
class InstrumentEvents final : public EventSink {
public:
    InstrumentEvents(EventSink& to, const std::optional<std::string>& instrument) : to_(to), instrument_(instrument) {}
    std::uint64_t push(Event event) override {
        const bool named = event.kind == EventKind::pick || event.kind == EventKind::select ||
                           event.kind == EventKind::control || event.kind == EventKind::state;
        if (named && instrument_) event.fields["instrument"] = *instrument_;
        return to_.push(std::move(event));
    }

private:
    EventSink& to_;
    const std::optional<std::string>& instrument_;
};

}  // namespace

// The commands of design/instrument-interface.md that change or read
// session state (interactive_commands.h). They run on a copy of the
// blueprint, without the document's lock.
CommandOutput Session::Impl::interactive_cmd(const CommandContext& ctx) {
    const std::string wanted = str_arg(ctx.invocation.args, cmd::AnnotationPickArgs::kInstrument);
    CommandTarget target;
    if (Error e = command_target(wanted, &target)) return CommandOutput::fail(e);
    const std::string& n = ctx.invocation.name;
    // The cursor moves over the steps that a window shows. The other commands read the open blueprint.
    const bool moves_cursor = n == "cursor.get" || n == "cursor.set" || n == "cursor.step";
    if (moves_cursor) target.history = wanted.empty() ? &window->history : &target.state->history;
    static const blueprint::Blueprint none;
    InstrumentEvents named(*events, target.instrument);
    InteractiveContext ic{target.blueprint ? *target.blueprint : none, target.blueprint.has_value(), target.state->values,
                          *target.history, &named, store.get(), &sources, options.resolve, workspace};
    if (n == "state.set" || n == "state.get" || n == "control.set") {
        CommandOutput out = state_command(ctx, ic);
        // The range of the window can read an input that the staged edit does not have.
        if (working->shown) show_instruments();
        return out;
    }
    if (n == "selection.set" || n == "selection.input" || n == "selection.get" || n == "annotation.pick")
        return selection_command(ctx, ic);
    CommandOutput out = cursor_command(ctx, ic);
    share_cursor();
    return out;
}

// What references and kept steps read when a panel resolves.
ChainContext Session::Impl::chain_context(const InstrumentHistory& history, const ShownValues& values) {
    const CursorState c = history.cursor();
    return ChainContext{&values.get(), &history, c.step, c.live};
}

blueprint::Blueprint Session::Impl::evaluation_blueprint(blueprint::Blueprint bp,
                                                         const std::optional<std::string>& instrument,
                                                         std::uint64_t document_id) const {
    if (options.scope_instrument_evaluations)
        scope_evaluation_sources(bp, workspace, instrument.value_or(""), document_id);
    bp.script_ids = programs_in_script(instrument, document_id).ids;
    return bp;
}

ScriptPrograms Session::Impl::programs_in_script(const std::optional<std::string>& instrument,
                                                 std::uint64_t document) const {
    std::lock_guard<std::mutex> lock(script_programs_mutex);
    const auto names = script_programs.find(instrument ? *instrument : "#" + std::to_string(document));
    return names == script_programs.end() ? ScriptPrograms{} : names->second;
}

const std::shared_ptr<InstrumentState>& Session::Impl::instrument_state(const std::string& key) {
    auto& state = states[key];
    if (!state) state = std::make_shared<InstrumentState>(key, history, ++parts);
    return state;
}

// The key of the state that the open blueprint has: the ID of its instrument, or for a draft the ID of its
// document. An instrument ID starts with a letter, thus the two never meet.
std::string Session::Impl::working_key(const Document& d) {
    return d.instrument_id ? *d.instrument_id : "#" + std::to_string(d.id);
}

// The key of the state that the window has. While a staged document waits, the window can still show the
// draft before it, whose document ID the staged document does not hold.
std::string Session::Impl::displayed_key(const Document& d) const {
    if (!d.staged || !d.displayed_blueprint) return working_key(d);
    if (d.displayed_instrument_id) return *d.displayed_instrument_id;
    if (window->key.rfind('#', 0) == 0) return window->key;
    return "#" + std::to_string(d.id) + "/displayed";
}

// Under doc_mutex. A state that has the new key already goes: a save over an instrument keeps the work of the
// draft that the person saved.
void Session::Impl::move_instrument_state(const std::string& from, const std::string& to) {
    const auto old = states.find(to);
    if (from == to || (old != states.end() && old->second == working)) return;
    auto held = states.extract(from);
    if (!held) return;
    if (old != states.end()) {
        if (window == old->second) window = held.mapped();
        ended_parts.push_back(old->second->part);
        states.erase(old);
    }
    held.key() = to;
    held.mapped()->key = to;
    states.insert(std::move(held));
    std::lock_guard<std::mutex> lock(script_programs_mutex);
    script_programs.erase(to);
    if (auto names = script_programs.extract(from)) {
        names.key() = to;
        script_programs.insert(std::move(names));
    }
}

void Session::Impl::drop_instrument_state(const std::string& key) {
    const auto it = states.find(key);
    if (it == states.end() || it->second == working || it->second == window) return;
    ended_parts.push_back(it->second->part);
    states.erase(it);
}

std::vector<std::shared_ptr<InstrumentState>> Session::Impl::shown_states() const {
    std::vector<std::shared_ptr<InstrumentState>> out;
    const auto add = [&](const std::shared_ptr<InstrumentState>& state) {
        if (state && std::find(out.begin(), out.end(), state) == out.end()) out.push_back(state);
    };
    for (const auto& state : {window, working, file}) add(state);
    for (const auto& [_, page] : browser_pages) add(page.state);
    return out;
}

void Session::Impl::show_instruments() {
    std::vector<HistoryInstrument> shown;
    for (const auto& state : shown_states()) {
        const std::shared_ptr<const ValueStore> values(state, &state->values);
        if (!state->shown) {
            shown.push_back({state->part, state->blueprint.value_or(blueprint::Blueprint{}), values});
            continue;
        }
        const auto fitted = std::make_shared<ShownValues>(*state, *state->shown);
        const bool own = &fitted->get() == values.get();
        shown.push_back({state->part, *state->shown, own ? values : std::shared_ptr<const ValueStore>(fitted, &fitted->get())});
        shown.push_back({state->part, *state->blueprint, values, true});
    }
    history.show(std::move(shown));
    for (const std::string& part : std::exchange(ended_parts, {})) history.forget(part);
    share_cursor();
}

void Session::Impl::share_cursor() {
    for (const auto& state : shown_states()) state->values.set_cursor(state->history.cursor());
}

void Session::Impl::saved_instruments_changed(std::map<std::string, std::int64_t> depths) {
    history.retain_depths(std::move(depths));
    saved_files_changed = true;
    if (options.on_instruments_changed) options.on_instruments_changed();
}

// The saved blueprint of an instrument as a document. An equal blueprint keeps the document that `doc` holds,
// because each cache of a page belongs to one document.
Error Session::Impl::load_saved(const std::string& instrument, std::shared_ptr<const Document>* doc) {
    LoadedBlueprint loaded = load_instrument(instrument, {});
    if (loaded.error) return Error(loaded.error.code, loaded.error.message, "args.instrument");
    if (*doc && (*doc)->instrument_id == instrument && (*doc)->blueprint == loaded.blueprint) return {};
    auto next = std::make_shared<Document>();
    {
        std::lock_guard<std::mutex> lock(doc_mutex);
        next->id = next_doc++;
    }
    next->saved_text = blueprint::to_toml(loaded.blueprint);
    next->blueprint = std::move(loaded.blueprint);
    next->instrument_id = instrument;
    next->path = std::move(loaded.path);
    *doc = std::move(next);
    return {};
}

// Makes the pages of the browser windows equal to what the windows name. The app window has its own page, thus
// a browser window with the same instrument (`app_key`) shares it. Returns whether the shown instruments changed.
bool Session::Impl::select_browser_pages(const std::string& app_key) {
    std::set<std::string> wanted;
    for (const auto& [_, browser] : browser_windows)
        if (!browser.instrument.empty() && browser.instrument != app_key) wanted.insert(browser.instrument);
    bool changed = false;
    const bool reload = std::exchange(saved_files_changed, false);
    for (auto it = browser_pages.begin(); it != browser_pages.end();) {
        auto& [id, page] = *it;
        const auto state = states.find(id);
        const bool same = state != states.end() && state->second == page.state;
        if (wanted.count(id) && same && (!reload || !load_saved(id, &page.doc))) {
            ++it;
            continue;
        }
        page.state->leave();
        it = browser_pages.erase(it);
        changed = true;
    }
    for (const std::string& id : wanted) {
        BrowserPage& page = browser_pages[id];
        if (!page.doc && load_saved(id, &page.doc)) {
            browser_pages.erase(id);   // The instrument went. Its windows get an answer without a page.
            continue;
        }
        if (!page.state) {
            page.state = instrument_state(id);
            changed = true;
        }
    }
    return changed;
}

// Resets the state of each browser page whose blueprint changed. `open` is the state of the open blueprint,
// which reset_instruments() resets.
bool Session::Impl::reset_browser_pages(const std::shared_ptr<InstrumentState>& open) {
    bool changed = false;
    for (auto& [id, page] : browser_pages) {
        const auto saved = evaluation_blueprint(page.doc->blueprint, id, page.doc->id);
        if (page.state == open || page.state->is_for(saved)) continue;
        page.state->reset(saved);
        changed = true;
    }
    return changed;
}

void Session::Impl::end_closed_windows() {
    bool ended = false;
    for (auto it = browser_windows.begin(); it != browser_windows.end();) {
        const bool closed = it->second.closed && *it->second.closed;
        it = closed ? browser_windows.erase(it) : std::next(it);
        ended = ended || closed;
    }
    if (ended) reset_instruments();
}

// Selects the states of the open blueprint and of the window, and resets each one whose blueprint is not the
// one that it was last reset for. A state that the window leaves keeps the work of the person.
void Session::Impl::reset_instruments() {
    blueprint::Blueprint now;
    std::optional<blueprint::Blueprint> displayed;
    std::string key, shown_key;
    {
        std::lock_guard<std::mutex> doc_lock(doc_mutex);
        if (doc) {
            key = working_key(*doc);
            shown_key = displayed_key(*doc);
        }
    }
    const std::shared_ptr<InstrumentState> next = instrument_state(key);
    bool browser_changed = select_browser_pages(shown_key);
    // The host names the programs before a state reads one of them.
    show_programs(next);
    browser_changed = reset_browser_pages(next) || browser_changed;
    {
        std::lock_guard<std::mutex> doc_lock(doc_mutex);
        if (doc) {
            now = evaluation_blueprint(doc->blueprint, doc->instrument_id, doc->id);
            if (shown_key != key || (doc->staged && doc->displayed_blueprint))
                displayed = evaluation_blueprint(*doc->displayed_blueprint, doc->displayed_instrument_id, doc->id);
        }
    }
    const std::shared_ptr<InstrumentState> shown = shown_key != key ? instrument_state(shown_key) : next;
    std::optional<blueprint::Blueprint> before_edit;
    // A staged edit of an instrument that a window shows.
    if (const auto page = browser_pages.find(key); shown != next && page != browser_pages.end())
        before_edit = evaluation_blueprint(page->second.doc->blueprint, key, page->second.doc->id);
    else if (shown == next)
        before_edit = displayed;
    if (before_edit && *before_edit == now) before_edit.reset();
    bool changed = browser_changed || working != next || window != shown || !ended_parts.empty();
    if (!next->is_for(now)) {
        next->reset(now);
        changed = true;
    }
    if (shown != next && !shown->is_for(*displayed)) {
        shown->reset(*displayed);
        changed = true;
    }
    changed = changed || next->shown != before_edit;
    if (window != shown) window->leave();
    {
        std::lock_guard<std::mutex> doc_lock(doc_mutex);
        for (const auto& state : {working, shown})
            if (state != next) state->shown.reset();
        next->shown = std::move(before_edit);
        working = next;
        window = shown;
    }
    if (changed) show_instruments();
}

// The intervention commands (design/gpu-programs.md).
CommandOutput Session::Impl::interpretation_cmd(const CommandContext& ctx) {
    RunControl* const control = run_control.load();
    if (!ctx.invocation.evaluation_owner.empty() &&
        (history.run() != ctx.invocation.evaluation_run ||
         (control && control->control_session() != ctx.invocation.evaluation_attachment)))
        return fail(caliper_codes::kInterpretRefused, "The evaluation run is no longer open.");
    if (!ctx.invocation.evaluation_owner.empty() && ctx.invocation.args.contains("request_id"))
        return interpretation_command(ctx, control, nullptr);
    CommandTarget target;
    if (Error e = command_target(str_arg(ctx.invocation.args, "instrument"), &target)) return CommandOutput::fail(e);
    if (!target.shown) return fail(caliper_codes::kInterpretRefused, "The source instrument is no longer open.");
    const bool is_open = target.blueprint.has_value();
    blueprint::Blueprint open;
    if (is_open) open = evaluation_blueprint(std::move(*target.blueprint), target.instrument, target.document);
    const auto arg_values = ctx.invocation.args.find("values");
    const bool has_source = ctx.invocation.args.contains("source") ||
                            (arg_values != ctx.invocation.args.end() && arg_values->contains("source"));
    // A queued inline stroke can outlive its document just like a source
    // reference. The registered watch also follows worker revocation.
    const bool stroke = ctx.invocation.name == "run.eval" &&
        ctx.invocation.args.contains("expand") && ctx.invocation.args.contains("reply") &&
        ctx.invocation.args.at("reply") == "full";
    if (!ctx.invocation.evaluation_owner.empty() && (has_source || stroke) &&
        open.evaluation_owner != ctx.invocation.evaluation_owner)
        return fail(caliper_codes::kInterpretRefused, "The source instrument is no longer open.");
    const ShownValues values(*target.state, open);
    const ChainContext chain = chain_context(*target.history, values);
    CommandSourceContext src{is_open ? &open : nullptr, store.get(), &sources, &chain, options.resolve};
    return interpretation_command(ctx, control, &src);
}

CommandOutput Session::Impl::intervene_cmd(const CommandContext& ctx) {
    blueprint::Blueprint open;
    bool is_open = false;
    {
        std::lock_guard<std::mutex> lock(doc_mutex);
        if (doc) {
            open = doc->blueprint;
            is_open = true;
        }
    }
    const ShownValues values(*working, open);
    const ChainContext chain = chain_context(working->open_history(), values);
    CommandSourceContext src{is_open ? &open : nullptr, store.get(), &sources, &chain, options.resolve};
    return intervene_command(ctx, run_control.load(), &src);
}

// The instrument id of the open blueprint, for the blueprint events of the journal.
std::string Session::Impl::open_instrument_id() const {
    std::lock_guard<std::mutex> lock(doc_mutex);
    return doc && doc->instrument_id ? *doc->instrument_id : std::string();
}

// Gives the open blueprint and the instrument of each browser window to the host of GPU programs
// (program_host.h, design/gpu-programs.md, Attachment), when one of them changed or when a host was
// set since. With no blueprint open, the first one is empty. Only the drain thread calls it.
void Session::Impl::show_programs(const std::shared_ptr<InstrumentState>& open) {
    ProgramHost* const host = program_host.load();
    if (!host && !hosted) return;
    std::vector<HostedInstrument> now;
    const auto add = [&](const std::shared_ptr<InstrumentState>& state, blueprint::Blueprint bp) {
        now.push_back({state->part, state->key, std::move(bp), std::shared_ptr<const ValueStore>(state, &state->values)});
    };
    blueprint::Blueprint opened;
    {
        std::lock_guard<std::mutex> doc_lock(doc_mutex);
        if (doc) opened = doc->blueprint;
    }
    add(open, std::move(opened));
    for (const auto& [_, page] : browser_pages)
        if (page.state != open) add(page.state, page.doc->blueprint);
    if (hosted && *hosted == now && hosted_by == host) return;
    hosted = now;
    hosted_by = host;
    ShownPrograms names;
    if (host) names = host->show(std::move(now));
    std::lock_guard<std::mutex> lock(script_programs_mutex);
    script_programs = std::move(names);
    open_state_key = open->key;
}

void Session::Impl::bind_all() {
    bind_document_undo();
    bind_loader_undo();
    bind_instrument_undo();
    auto bind = [this](const char* name, CommandOutput (Impl::*fn)(const CommandContext&)) {
        registry->bind(name, [this, fn](const CommandContext& ctx) {
            // In a preview only the edits of the open blueprint run; any other
            // change of the workspace is refused, quietly.
            const std::string& n = ctx.invocation.name;
            if (!ctx.invocation.preview.empty() && ctx.descriptor.mutates && !is_blueprint_edit_command(n) &&
                n != "preview.commit") {
                CommandOutput out = fail(caliper_codes::kPreviewNotPreviewable,
                                         n + " changes the workspace beyond the open blueprint, so it cannot run in a "
                                             "preview; send it without the preview.",
                                         "preview");
                out.no_effect = true;
                return out;
            }
            return (this->*fn)(ctx);
        });
    };
    bind("catalog.list", &Impl::catalog_list);
    bind("catalog.describe", &Impl::catalog_describe);
    bind("catalog.sample", &Impl::catalog_sample);
    bind("data.query", &Impl::data_query);
    bind("data.import", &Impl::data_import);
    bind("loader.list", &Impl::loader_list);
    bind("loader.describe", &Impl::loader_describe);
    bind("loader.create", &Impl::loader_create);
    bind("loader.update", &Impl::loader_update);
    bind("loader.run", &Impl::loader_run);
    bind("loader.delete", &Impl::loader_delete);
    bind("blueprint.new", &Impl::blueprint_new);
    bind("blueprint.open", &Impl::blueprint_open);
    bind("blueprint.get", &Impl::blueprint_get);
    bind("blueprint.validate", &Impl::blueprint_validate);
    for (const char* name : {"blueprint.set_text", "source.add", "source.patch", "source.remove", "panel.create",
                             "panel.patch", "panel.remove", "layout.place", "layout.set", "layout.lock",
                             "control.create", "control.patch", "control.remove", "program.create", "program.patch",
                             "program.remove", "state.create", "state.patch", "state.remove", "entity.set",
                             "entity.remove", "annotation.set", "annotation.remove", "camera.save"})
        bind(name, &Impl::blueprint_edit);
    // The session state of instruments (design/instrument-interface.md).
    for (const char* name : {"state.set", "state.get", "control.set", "annotation.pick", "selection.input", "selection.set",
                             "selection.get", "cursor.get", "cursor.set", "cursor.step"})
        bind(name, &Impl::interactive_cmd);
    bind("stroke.input", &Impl::stroke_input);
    // The programs and interventions (design/gpu-programs.md).
    bind("program.status", &Impl::program_cmd);
    for (const char* name : {"piece.check", "piece.list", "piece.show", "piece.copy", "piece.update", "piece.remove"})
        bind(name, &Impl::piece_cmd);
    bind("piece.save", &Impl::piece_save);
    bind("program.read", &Impl::resource_cmd);
    for (const char* name : {"intervene.points", "intervene.set", "intervene.clear", "intervene.list"})
        bind(name, &Impl::intervene_cmd);
    for (const char* name : {"feature.dictionary", "feature.show", "feature.examples", "trace.run", "trace.status",
                             "trace.read", "patch.sweep", "trace.validate", "run.eval"})
        bind(name, &Impl::interpretation_cmd);
    // The run commands and events.wait (design/instruments.md).
    for (const char* name : {"run.state", "run.set_param", "run.action", "run.pause"}) bind(name, &Impl::run_cmd);
    for (const char* name : {"run.list", "run.start", "run.fork", "run.stop", "run.logs"})
        bind(name, &Impl::runner_cmd);
    bind("events.wait", &Impl::events_wait);
    // The side chat's conversation (chat_control.h), the person's own.
    for (const char* name : {"chat.get", "chat.send", "chat.cancel", "chat.answer"}) bind(name, &Impl::chat_cmd);
    bind("preview.begin", &Impl::preview_begin);
    bind("preview.diff", &Impl::preview_diff);
    bind("preview.commit", &Impl::preview_commit);
    bind("preview.discard", &Impl::preview_discard);
    bind("instrument.save", &Impl::instrument_save);
    bind("instrument.open", &Impl::instrument_open);
    bind("instrument.copy", &Impl::instrument_file_command);
    bind("instrument.rename", &Impl::instrument_file_command);
    bind("instrument.remove", &Impl::instrument_file_command);
    bind("instrument.list", &Impl::instrument_list);
    bind("panel.data", &Impl::panel_data);
    bind("page.snapshot", &Impl::page_snapshot);
    bind("review.status", &Impl::review_status);
    bind("approval.cancel", &Impl::approval_cancel);
    bind("approval.result", &Impl::approval_result);
    bind("approval.decide", &Impl::approval_decide);
    bind("provenance.approve", &Impl::provenance_approve);
}

// ---- Session public interface ----------------------------------------------

Session::Session(LuauChecks checks) : impl_(std::make_unique<Impl>(checks)) {}

Session::~Session() { close(); }

Session::Open Session::open(LuauChecks checks, const std::string& workspace, SessionOptions options,
                            JobControl* control) {
    Open out;
    try {
        std::unique_ptr<Session> s(new Session(checks));
        Impl& im = *s->impl_;
        im.events = options.events ? options.events : std::make_shared<EventRing>();
        im.options = std::move(options);
        // The person's settings that set what an agent may do: no command
        // writes, replaces or removes them (loaders/paths.h).
        protect_file(im.options.permissions_file);
        for (const std::string& f : im.options.protected_files) protect_file(f);
        std::error_code ec;
        const auto root = fs::u8path(workspace);
        fs::create_directories(root, ec);
        const auto canonical = fs::canonical(root, ec);
        if (!ec) ec = caliper_workspace::ensure_directory(canonical, "session");
        if (!ec) im.checkpoint_owner = std::make_unique<caliper_workspace::WorkspaceLock>(canonical, ec, "session", false);
        if (ec) {
            const bool busy = ec == std::errc::resource_unavailable_try_again;
            out.error = Error(busy ? caliper_codes::kSessionStateOwned : caliper_codes::kSessionIo,
                              busy ? "Another session owns the workspace checkpoint." : ec.message(), workspace);
            return out;
        }
        StoreOpen opened = LoaderStore::open(workspace, im.options.store);
        if (opened.error) {
            out.error = opened.error;
            return out;
        }
        im.store = std::move(opened.store);
        im.workspace = im.store->workspace();
        protect_file((im.ws() / caliper_workspace::kBundledFiles).u8string());
        ec = caliper_workspace::ensure_directory(im.ws(), "instruments");
        if (!ec) ec = caliper_workspace::clean_instrument_staging(im.ws(), control);
        if (ec == std::errc::operation_canceled && control && control->cancelled()) {
            out.error = Error(caliper_codes::kCommandCancelled, "The workspace open was cancelled.", workspace);
            return out;
        }
        if (ec) {
            out.error = Error(caliper_codes::kSessionIo, "The instruments folder could not be opened: " + ec.message());
            return out;
        }
        im.provider = std::make_shared<LoaderCatalogProvider>(*im.store);
        im.catalog = std::make_shared<Catalog>();
        if (Error e = im.catalog->add_provider("loaders", im.provider, 10)) {
            out.error = e;
            return out;
        }
        // Each journaled command also reaches the event ring, before the app's
        // own hook (design/instruments.md, Event Feeds).
        im.options.journal.on_append = [ring = im.events, self = &im, app = std::move(im.options.journal.on_append)](
                                           const JournalEvent& e) {
            // The journal appends after the command's handler returned, so
            // the open blueprint is not locked here.
            // Run controls and Detach have no document changes to reconcile.
            // A launch can submit a separate instrument.open. Only that command changes the document.
            if (journals_outside_history(e.name) || e.name.rfind("window.", 0) == 0) {
                if (app) app(e);
                return;
            }
            // A version that no program pins changes the workspace alone.
            if (e.event != event_verb::kDo || e.name != "piece.update" || self->update_moved_pins)
                note_journal_event(*ring, e, self->open_instrument_id());
            // The drain owns the program host and the journal, including job replies.
            self->reset_instruments();
            if (app) app(e);
        };
        const std::string journal_file = (im.ws() / "journal" / "commands.jsonl").u8string();
        if (touches_protected_file(journal_file)) {
            out.error = Error(caliper_codes::kSessionProtectedFile,
                              "The command journal would be written into a protected settings file, so the workspace "
                              "was not opened.",
                              journal_file);
            return out;
        }
        CommandJournal::Open j = CommandJournal::open(journal_file, im.options.journal);
        if (j.error) {
            out.error = j.error;
            return out;
        }
        im.journal = std::move(j.journal);
        im.registry = std::make_unique<CommandRegistry>(im.options.registry);
        if (Error e = im.registry->add_all(command_table())) {
            out.error = e;
            return out;
        }
        im.registry->set_journal(im.journal.get());
        Impl* raw = &im;
        im.registry->set_approval_policy(
            [raw](const CommandDescriptor& d, const CommandInvocation& inv) { return raw->policy(d, inv); });
        im.registry->set_approval_review(
            [raw](const CommandDescriptor&, const CommandInvocation& inv) { return raw->parked_review(inv); });
        im.registry->set_approval_notes(
            [raw](const CommandDescriptor&, const CommandInvocation& inv) { return raw->note_of(inv); });
        im.registry->set_approval_observer(
            [raw](const std::string& id, const CommandInvocation& inv) {
                std::string target;
                if (inv.name == "run.set_param" || inv.name == "run.action") target = str_arg(inv.args, "name");
                return raw->events->request_approval({id, inv.name, ApprovalState::Requested, target, {}, {}}, inv.origin);
            });
        if (!im.options.permissions_file.empty()) im.load_perms();
        for (CommandOrigin o : {CommandOrigin::ui, CommandOrigin::builder, CommandOrigin::agent, CommandOrigin::mcp,
                                CommandOrigin::api})
            im.review_on[static_cast<std::size_t>(o)].store(im.options.review.on(o));
        im.bind_all();
        const bool repaired = im.restore_state();
        im.state_writer = std::make_unique<SessionStateWriter>(
            [report = im.options.on_state_problem](const std::string& message) {
                Impl::report_state_problem(report, caliper_codes::kSessionStateWrite, message);
            });
        im.registry->set_history_observer([raw](bool changed) {
            if (changed) raw->state_changed();
            else raw->state_writer->retry();
        });
        if (repaired) im.state_changed();
        im.checkpoint();
        im.queue = std::make_unique<CommandQueue>(*im.registry, im.options.queue);
        im.queue->on_applied([raw](const DrainToken&) { raw->checkpoint(); });
        im.jobs = std::make_unique<CommandJobs>(im, *im.queue, *im.events, im.options.job_worker,
                                                im.store->take_writer());
        // The registry asks the claim table at admission and starts the
        // history jobs through it.
        im.registry->set_claim_gate({
            [raw](const ResourceClaims& claims) { return raw->jobs->holder(claims); },
            [raw](const CommandContext& ctx, const ResourceClaims& claims, JobPlan plan) {
                return raw->jobs->prepare_history(raw->queue->token(), ctx, claims, std::move(plan));
            }});
        // The jobs give the first three close steps. The session states its own end.
        im.queue->close_steps().ended = [raw](const DrainToken&, const End& end) {
            raw->end_page_updates();
            raw->events->push(session_end_event(end));
        };
        im.registry->bind("session.close", [raw](const CommandContext& ctx) {
            if (!ctx.invocation.local_window())
                return CommandOutput::fail(Error(caliper_codes::kCommandNotAllowed,
                                                 "Only the app window or the owner of the session closes it.", "origin"));
            const bool quit =
                ctx.invocation.args.value(cmd::SessionCloseArgs::kEnd, cmd::SessionCloseArgs::kEndDefault) ==
                cmd::SessionCloseArgs::kEndShutdown;
            End end(quit ? EndReason::shutdown : EndReason::normal,
                    ctx.invocation.args.value(cmd::SessionCloseArgs::kReason, quit ? "The owner of the session ended."
                                                            : "The person closed the workspace."));
            return CommandOutput::ok({{"closing", raw->queue->close(*ctx.drain, std::move(end))}});
        });
        im.registry->bind("job.cancel", [raw](const CommandContext& ctx) {
            const auto job = ctx.invocation.args.at("job").get<std::uint64_t>();
            if (!raw->jobs->allows(job, ctx.invocation))
                return fail(caliper_codes::kCommandNotAllowed, "Only the caller or the person can cancel this job.",
                            "args.job");
            return CommandOutput::ok({{"requested", raw->jobs->cancel(*ctx.drain, job)}});
        });
        // Later file jobs supply the saved depths with their replies (rule G3).
        im.history.retain_depths(saved_history_depths(workspace, im.options.scope_instrument_evaluations));
        out.session = std::move(s);
    } catch (const std::exception& e) {
        out.error = Error(caliper_codes::kSessionOpenFailed,
                          std::string("The workspace could not be opened: ") + e.what(), workspace);
    }
    return out;
}

const std::string& Session::workspace() const { return impl_->workspace; }
CommandRegistry& Session::registry() { return *impl_->registry; }
CommandQueue& Session::queue() { return *impl_->queue; }

std::future<CommandResult> Session::submit_window_action(WindowAction action, std::function<Error()> apply,
                                                         std::string detail) {
    CommandQueue::Item item;
    item.kind = QueuedItem::Kind::window;
    if (action == WindowAction::add_rule) item.approval = detail;
    item.window = [this, action, apply = std::move(apply), detail = std::move(detail)] {
        if (action == WindowAction::add_rule) {
            const auto pending = registry().pending_approvals();
            if (std::none_of(pending.begin(), pending.end(), [&](const auto& p) { return p.approval == detail; }))
                return Error(caliper_codes::kCommandUnknownApproval, "The approval is no longer pending.");
        }
        const bool permission = action == WindowAction::set_mode || action == WindowAction::add_rule ||
                                action == WindowAction::remove_rule;
        const auto before = permission ? std::optional(impl_->permissions_in_force()) : std::nullopt;
        const auto error = apply();
        JournalEvent entry;
        Event notice;
        notice.kind = EventKind::window;
        switch (action) {
            case WindowAction::set_mode: entry.name = "window.set_mode"; break;
            case WindowAction::add_rule: entry.name = "window.add_rule"; break;
            case WindowAction::remove_rule: entry.name = "window.remove_rule"; break;
            case WindowAction::run: entry.name = "window.run"; break;
            case WindowAction::home: entry.name = "window.home"; break;
            case WindowAction::show: entry.name = "window.show"; break;
            case WindowAction::clear_jobs: entry.name = "window.clear_jobs"; break;
            case WindowAction::attach:
                entry.name = "window.attach";
                if (!detail.empty()) {
                    // Only the in-process handler needs the credential. Both records use the same public link.
                    auto link = detail.substr(0, detail.find_first_of("?#"));
                    const auto scheme = link.find("://");
                    const auto host = scheme == std::string::npos ? 0 : scheme + 3;
                    const auto at = link.rfind('@', link.find('/', host));
                    if (at != std::string::npos && at >= host) link.erase(host, at + 1 - host);
                    entry.args["link"] = link;
                    notice.fields["link"] = link;
                }
                break;
        }
        entry.ok = !error;
        entry.error = error.code;
        impl_->journal->append(entry);
        // A refused action can leave the permissions as they were, and a restriction holds also after a failed save.
        if (permission && *before == impl_->permissions_in_force()) return error;
        // A permission notice reveals neither the principal nor the rule or mode.
        notice.fields["command"] = permission ? "window.permissions" : entry.name;
        events().push(std::move(notice));
        return error;
    };
    return queue().enqueue(std::move(item));
}
LoaderStore& Session::store() { return *impl_->store; }
Catalog& Session::catalog() { return *impl_->catalog; }

CommandResult Session::invoke(CommandInvocation invocation) {
    return queue().invoke(std::move(invocation));
}

CommandResult Session::follow_job(CommandResult receipt) { return impl_->jobs->follow(std::move(receipt)); }
bool Session::has_command_jobs() const { return impl_->jobs->active(); }
void Session::request_clear_finished_jobs() {
    submit_window_action(WindowAction::clear_jobs, [this] {
        impl_->jobs->clear_finished();
        return Error{};
    });
}

void Session::set_run_control(RunControl* control) {
    impl_->queue->check_sequence();
    impl_->run_control.store(control);
}
void Session::set_model_runner(ModelRunner* runner) {
    impl_->queue->check_sequence();
    impl_->model_runner.store(runner);
}
ModelRunner* Session::model_runner() const { return impl_->model_runner.load(); }
void Session::set_chat_control(ChatControl* control) {
    impl_->queue->check_sequence();
    impl_->chat_control.store(control);
}
void Session::set_program_host(ProgramHost* host) {
    impl_->queue->check_sequence();
    impl_->program_host.store(host);
    impl_->hosts_dirty.store(true, std::memory_order_release);
}
ProgramHost* Session::program_host() const { return impl_->program_host.load(); }
void Session::set_draw_host(DrawStatusHost* host) {
    impl_->queue->check_sequence();
    impl_->draw_host.store(host);
}
std::shared_ptr<const FrameSnapshot> Session::publish_frame(double playback_seconds) {
    impl_->queue->check_sequence();
    if (playback_seconds > 0) {
        impl_->history.tick(playback_seconds);
        impl_->share_cursor();
    }
    return impl_->publish_frame();
}

std::shared_ptr<const FrameSnapshot> Session::window_frame() {
    return impl_->queue->can_follow_job() ? publish_frame() : frame_snapshot();
}

std::shared_ptr<const FrameSnapshot> Session::frame_snapshot() const {
    impl_->queue->check_sequence();
    return impl_->published;
}

void Session::set_page_run_transition(PageRunTransition transition, std::string failure,
                                      std::optional<RunReadout> readout) {
    impl_->queue->check_sequence();
    std::lock_guard<std::mutex> lock(impl_->page_run_mutex);
    impl_->page_run_transition = transition;
    impl_->page_run_failure = std::move(failure);
    impl_->page_run_readout = std::move(readout);
}

void Session::note_page_command(const std::string& panel, const std::string& command, const Error& error,
                                bool piece_write) {
    impl_->queue->check_sequence();
    const auto& frame = impl_->published;
    if (!frame || !frame->page || error.code == caliper_codes::kCommandNeedsApproval) return;
    impl_->queue->post_reply([im = impl_.get(), key = impl_->window->key, panel, command, error, piece_write,
                              document = frame->blueprint->document, run = frame->page->run,
                              attachment = frame->page->run_attachment] {
        const auto shown = im->states.find(key);
        if (shown == im->states.end()) return;
        InstrumentState& state = *shown->second;
        if (state.notice_document != document || state.notice_run != run || state.notice_attachment != attachment)
            state.notices.clear();
        state.notice_document = document;
        state.notice_run = run;
        state.notice_attachment = attachment;
        auto& notices = state.notices;
        const auto it = notices.find(panel);
        if (error) notices[panel] = {command, error};
        else if (it != notices.end() && (!piece_write || it->second.command == command)) notices.erase(it);
    });
}

DrawStatusHost* Session::draw_host() const { return impl_->draw_host.load(); }
void Session::reconcile_hosts() {
    impl_->queue->check_sequence();
    if (impl_->hosts_dirty.exchange(false, std::memory_order_acq_rel)) impl_->reset_instruments();
}
RunControl* Session::run_control() const { return impl_->run_control.load(); }
EventRing& Session::events() { return *impl_->events; }

std::optional<CommandResult> Session::follow_approval(const std::string& id, std::optional<std::uint64_t>& cursor) {
    const EventFilter filter{{EventKind::approval}, {}};
    if (cursor && *cursor == events().latest()) return {};
    auto matches = [&](const Event& event) { return event.fields.at("approval") == id; };
    if (cursor) {
        const auto changes = events().read(*cursor, filter, EventRing::kCapacity);
        cursor = changes.cursor;
        if (!changes.lost && std::none_of(changes.events.begin(), changes.events.end(), [&](const Event& event) {
                return matches(event) && event.fields.at("state") != "requested";
            })) return {};
    }
    // A missed end and a still open card differ in the current snapshot.
    const auto current = events().snapshot(filter);
    cursor = current.cursor;
    if (std::any_of(current.events.begin(), current.events.end(), matches)) return {};
    cursor.reset();
    if (auto result = queue().approval_outcome(id)) return result;
    return CommandResult::failure({}, Error(caliper_codes::kCommandUnknownApproval,
                                             "The command result is no longer available.", id));
}
ValueStore& Session::values() { return impl_->working->values; }
StepHistory& Session::history() { return impl_->history; }
StepHistorySource& Session::open_history() { return impl_->working->open_history(); }

void Session::set_host(std::shared_ptr<SessionHost> host) {
    impl_->queue->check_sequence();
    Impl& im = *impl_;
    {
        std::lock_guard<std::mutex> lock(im.host_mutex);
        im.host = host;
    }
    if (!host) {
        for (const auto& name : session_host_commands()) im.registry->bind(name, {});
        return;
    }
    Impl* raw = &im;
    for (const char* name : {"camera.get", "camera.set"})
        im.registry->bind(name, [raw](const CommandContext& ctx) {
            const auto& inv = ctx.invocation;
            if (inv.name == "camera.set" && inv.args.contains("view") && inv.args.contains("orbit"))
                return fail(caliper_codes::kCommandInvalidArgs, "camera.set takes view or orbit.", "args");
            auto h = raw->current_host();
            return h ? h->camera_command(inv.name, inv.args)
                     : fail(caliper_codes::kCommandNotBound, inv.name + " needs the app.");
        });
    im.registry->bind("app.info", [raw](const CommandContext&) {
        auto h = raw->current_host();
        return h ? h->app_info() : fail(caliper_codes::kCommandNotBound, "app.info needs the app.");
    });
    im.registry->bind("app.instruments", [raw](const CommandContext&) {
        auto h = raw->current_host();
        return h ? h->app_instruments() : fail(caliper_codes::kCommandNotBound, "app.instruments needs the app.");
    });
    im.registry->bind("app.launch", [raw](const CommandContext& ctx) {
        auto h = raw->current_host();
        return h ? h->app_launch(str_arg(ctx.invocation.args, "id"), ctx.invocation)
                 : fail(caliper_codes::kCommandNotBound, "app.launch needs the app.");
    });
    // The controls of the person: the app window and its browser session have them, and no other caller.
    const auto bind_person = [&](const char* name, auto run) {
        im.registry->bind(name, [raw, run](const CommandContext& ctx) {
            const auto& inv = ctx.invocation;
            const bool browser = inv.origin == CommandOrigin::ui && inv.client == "browser" && !inv.connection.empty();
            if (!inv.local_window() && !browser)
                return fail(caliper_codes::kCommandNotAllowed, "Only the app window and its browser session have this control.", "origin");
            auto h = raw->current_host();
            return h ? run(*h, inv.args) : fail(caliper_codes::kCommandNotBound, "The command needs the app.");
        });
    };
    bind_person("app.detach", [](SessionHost& h, const json& args) { return h.app_detach(str_arg(args, "attachment")); });
    bind_person("app.open_tab", [](SessionHost& h, const json& args) { return h.app_open_tab(str_arg(args, "id")); });
    bind_person("app.decide_save", [](SessionHost& h, const json& args) {
        const std::string decision = str_arg(args, "decision");
        return h.app_decide_save(str_arg(args, "question"), decision == "save"        ? SaveAnswer::save
                                                            : decision == "dont_save" ? SaveAnswer::dont_save
                                                                                      : SaveAnswer::cancel);
    });
    im.registry->bind("app.stop_instrument", [raw](const CommandContext& ctx) {
        auto h = raw->current_host();
        return h ? h->app_stop_instrument(str_arg(ctx.invocation.args, "id"))
                 : fail(caliper_codes::kCommandNotBound, "The command needs the app.");
    });
    im.registry->bind("capture.frame", [raw](const CommandContext&) {
        auto h = raw->current_host();
        return h ? h->capture_frame() : fail(caliper_codes::kCommandNotBound, "capture.frame needs the app.");
    });
    im.registry->bind("panel.render", [raw](const CommandContext& ctx) { return raw->panel_render(ctx); });
    im.registry->bind("blueprint.check", [raw](const CommandContext& ctx) { return raw->blueprint_check(ctx); });
}

std::optional<OpenBlueprint> Session::open_blueprint() const {
    std::lock_guard<std::mutex> lock(impl_->doc_mutex);
    if (!impl_->doc) return std::nullopt;
    const Document& d = *impl_->doc;
    return OpenBlueprint{impl_->evaluation_blueprint(d.blueprint, d.instrument_id, d.id),
                         d.instrument_id, d.path, d.dirty(), blueprint::to_toml(d.blueprint), d.id};
}

bool Session::open_blueprint_staged() const {
    std::lock_guard<std::mutex> lock(impl_->doc_mutex);
    return impl_->doc && impl_->doc->staged;
}

std::optional<OpenBlueprint> Session::displayed_open_blueprint() const {
    std::lock_guard<std::mutex> lock(impl_->doc_mutex);
    if (!impl_->doc) return std::nullopt;
    const Document& d = *impl_->doc;
    if (!d.staged) {
        return OpenBlueprint{impl_->evaluation_blueprint(d.blueprint, d.instrument_id, d.id),
                             d.instrument_id, d.path, d.dirty(), blueprint::to_toml(d.blueprint), d.id};
    }
    if (!d.displayed_blueprint) return std::nullopt;
    const std::string text = blueprint::to_toml(*d.displayed_blueprint);
    const bool dirty = !d.displayed_path || text != d.displayed_saved_text;
    return OpenBlueprint{impl_->evaluation_blueprint(*d.displayed_blueprint, d.displayed_instrument_id, d.id),
                         d.displayed_instrument_id, d.displayed_path, dirty, text, d.id};
}

blueprint::SourceResolver Session::source_resolver() const { return impl_->resolver(); }

PanelData Session::resolve(std::string_view panel_id, std::string_view preview) const {
    std::shared_ptr<const Document> document;
    std::shared_ptr<const Preview> view;
    std::shared_ptr<InstrumentState> state;
    const InstrumentHistory* history = nullptr;
    PanelData out;
    out.panel = std::string(panel_id);
    if (!preview.empty()) {
        out.error = impl_->read_preview(preview, view, document);
        if (out.error) return out;
        std::lock_guard<std::mutex> lock(impl_->doc_mutex);
        state = impl_->working;
        history = &state->open_history();
    } else {
        std::lock_guard<std::mutex> lock(impl_->doc_mutex);
        document = impl_->doc;
        state = impl_->working;
        history = &state->open_history();
        if (!document) {
            out.error = Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.");
            return out;
        }
    }
    const auto s = impl_->evaluation_blueprint(view ? view->shadow : document->blueprint,
                                                document->instrument_id, document->id);
    const ShownValues values(*state, s);
    const ChainContext chain = impl_->chain_context(*history, values);
    return resolve_panel(s, panel_id, *impl_->store, impl_->options.resolve, &impl_->sources, &chain);
}

PanelData Session::resolve_displayed(std::string_view panel_id) const {
    blueprint::Blueprint s;
    std::shared_ptr<const InstrumentState> state;
    {
        std::lock_guard<std::mutex> lock(impl_->doc_mutex);
        state = impl_->window;
        PanelData out;
        out.panel = std::string(panel_id);
        if (!impl_->doc) {
            out.error = Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.");
            return out;
        }
        const Document& d = *impl_->doc;
        if (d.staged) {
            if (!d.displayed_blueprint) {
                out.error = Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.");
                return out;
            }
            s = impl_->evaluation_blueprint(*d.displayed_blueprint, d.displayed_instrument_id, d.id);
        } else {
            s = impl_->evaluation_blueprint(d.blueprint, d.instrument_id, d.id);
        }
    }
    const ShownValues values(*state, s);
    const ChainContext chain = impl_->chain_context(state->history, values);
    return resolve_panel(s, panel_id, *impl_->store, impl_->options.resolve, &impl_->sources, &chain);
}

Error Session::Impl::read_preview(std::string_view id, std::shared_ptr<const Preview>& view,
                                  std::shared_ptr<const Document>& document) {
    std::lock_guard<std::mutex> lock(doc_mutex);
    if (!doc) return Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.");
    PreviewEntry* entry = nullptr;
    if (Error error = find_preview(std::string(id), "preview", &entry)) return error;
    if (entry->conflict) return entry->conflict;
    document = doc;
    view = entry->version;
    return {};
}

PreviewState Session::preview(std::string_view id) const {
    PreviewState out;
    out.id = std::string(id);
    std::shared_ptr<const Preview> p;
    std::shared_ptr<const Document> document;
    out.error = impl_->read_preview(id, p, document);
    if (out.error) return out;
    const Document& d = *document;
    const std::string text = blueprint::to_toml(p->shadow);
    out.blueprint = OpenBlueprint{p->shadow, d.instrument_id, d.path, d.saved_file_changed || !d.path || text != d.saved_text, text, d.id};
    out.edits = p->stack.size();
    out.panel = p->panel;
    out.source = p->source;
    return out;
}

DataSources& Session::data_sources() { return impl_->sources; }

void Session::close() {
    {
        std::lock_guard<std::mutex> lock(impl_->close_mutex);
        if (impl_->closed) return;
        impl_->closed = true;
    }
    // A host that closed the queue with session.close finds it shut down here.
    if (impl_->queue) impl_->queue->shutdown(End(EndReason::shutdown, "The owner released the session."));
    else if (impl_->registry) impl_->registry->stop_commands();
    if (impl_->state_writer) impl_->state_writer->close();
    // Only the creator closes the ring. A failed open may share it with
    // the host job that must still publish the failure.
    if (impl_->events && !impl_->options.events) impl_->events->close();
    else if (impl_->queue) impl_->events->end_session();
    if (impl_->registry) impl_->registry->set_journal(nullptr);
    if (impl_->journal) impl_->journal->close();
    impl_->checkpoint_owner.reset();
}

BlueprintReplay replay_blueprint_journal(LuauChecks checks, const std::string& workspace) {
    BlueprintReplay out;
    try {
        std::error_code ec;
        const fs::path canonical = fs::canonical(fs::u8path(workspace), ec);
        if (ec) {
            out.error = Error(caliper_codes::kSessionIo, "The workspace folder does not exist.", workspace);
            return out;
        }
        const JournalRead read = read_journal((canonical / "journal" / "commands.jsonl").u8string());
        out.problems = read.problems;
        if (read.error) {
            out.error = read.error;
            return out;
        }
        // A session-less Impl serves the file reading of blueprint.open and instrument.open.
        Session::Impl im(checks);
        im.workspace = canonical.u8string();
        const blueprint::SourceResolver none;
        std::optional<blueprint::Blueprint> current;
        auto apply = [&](const JournalEvent& e) -> Error {
            const json& args = e.args;
            if (e.name == "blueprint.new") {
                current = new_blueprint_from_args(args);
                return {};
            }
            if (e.name == "blueprint.open" || e.name == "instrument.open") {
                LoadedBlueprint loaded = e.name == "blueprint.open" ? im.load_blueprint_file(str_arg(args, "path"), none)
                                                          : im.load_instrument(str_arg(args, "id"), none);
                if (loaded.error) return loaded.error;
                current = std::move(loaded.blueprint);
                return {};
            }
            if (e.name == "provenance.approve") {
                if (!current)
                    return Error(caliper_codes::kJournalApplyFailed, e.name + " ran with no open blueprint.");
                if (current->provenance.foreign) {
                    const std::string target = str_arg(args, "target");
                    const std::string sha256 = str_arg(args, "sha256");
                    bool updated = false;
                    for (blueprint::ReviewedSource& rp : current->provenance.reviewed) {
                        if (rp.target == target) {
                            rp.sha256 = sha256;
                            updated = true;
                            break;
                        }
                    }
                    if (!updated && current->provenance.reviewed.size() < blueprint::program_limits::kPrograms)
                        current->provenance.reviewed.push_back(blueprint::ReviewedSource{target, sha256});
                }
                return {};
            }
            if (!is_blueprint_edit_command(e.name) || bool_arg(args, "dry_run", false)) return {};
            if (!current)
                return Error(caliper_codes::kJournalApplyFailed, e.name + " ran with no open blueprint.");
            BlueprintEdit edit = apply_blueprint_edit(checks, *current, e.name, args, none);
            if (edit.error) return edit.error;
            current = std::move(edit.blueprint);
            return {};
        };
        JournalReplay r = replay_journal(read.events, apply);
        out.applied = std::move(r.applied);
        out.error = r.error;
        out.blueprint = std::move(current);
    } catch (const std::exception& e) {
        out.error = Error(caliper_codes::kJournalApplyFailed, e.what());
    }
    return out;
}

}  // namespace caliper_builder
