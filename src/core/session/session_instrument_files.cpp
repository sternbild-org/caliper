#include "core/session/session_internal.h"
#include <core/command_keys.gen.h>
#include "core/session/piece_usage.h"
#include "core/workspace/workspace_files.h"

#include <cstdio>
#include <stdexcept>

namespace caliper_builder {

using namespace session_detail;
using namespace session_internal;

std::string session_detail::instrument_digest(const SavedInstrument& files) {
    return command_sha256_hex(files.manifest + std::string(1, '\0') + files.blueprint);
}

namespace {

constexpr char kInstrumentFiles[] = "instrument_files";

json saved_fields(const std::optional<SavedInstrument>& files) {
    if (!files) return nullptr;
    return {{"id", files->id}, {"manifest", files->manifest}, {"blueprint", files->blueprint}};
}

std::optional<SavedInstrument> read_saved(const json& fields) {
    if (fields.is_null()) return std::nullopt;
    SavedInstrument files;
    files.id = fields.at("id").get<std::string>();
    const auto& manifest = fields.at("manifest").get_ref<const std::string&>();
    const auto& blueprint_text = fields.at("blueprint").get_ref<const std::string&>();
    if (fields.size() != 3 || !valid_id(files.id) || manifest.size() > kMaxManifestBytes ||
        blueprint_text.size() > blueprint::limits::kTextBytes)
        throw std::invalid_argument("Invalid saved instrument fields.");
    files.manifest = manifest;
    if (parse_saved_manifest(files, files.id)) throw std::invalid_argument("Invalid saved instrument manifest.");
    files.blueprint = blueprint_text;
    return files;
}

struct InstrumentChange {
    std::optional<SavedInstrument> before;
    std::optional<SavedInstrument> after;
    std::uint64_t detached_doc = 0;
    std::uint64_t detached_display = 0;
};

// A removal keeps the working text and its saved baseline in the session.
// Undo can then attach that same draft again, including its unsaved edits.
void update_home(std::optional<std::string>& id, std::optional<std::string>& path, std::uint64_t doc,
                 std::uint64_t& detached, const SavedInstrument* from, const SavedInstrument* to) {
    if (from) {
        if (id != from->id) return;
    } else if (!to || id || detached != doc) {
        return;
    }
    if (to) {
        id = to->id;
        path = "instruments/" + to->id + "/" + to->blueprint_name;
        detached = 0;
    } else {
        id.reset();
        path.reset();
        detached = doc;
    }
}

bool valid_instrument_files(const json& fields) {
    if (fields.size() != 4 || !fields.at("detached_doc").is_number_unsigned() ||
        !fields.at("detached_display").is_number_unsigned()) return false;
    const auto before = read_saved(fields.at("before"));
    const auto after = read_saved(fields.at("after"));
    return (before || after) && (!before || !after ||
        (before->id != after->id && before->manifest_id == after->manifest_id && before->blueprint == after->blueprint));
}

Error write_change(const fs::path& root, const InstrumentChange& change, bool reverse, bool history, bool& published) {
    const auto& from = reverse ? change.after : change.before;
    const auto& to = reverse ? change.before : change.after;
    return change_instrument_files(root, from ? &*from : nullptr, to ? &*to : nullptr, history, published);
}

void apply_change(Session::Impl& owner, InstrumentChange& change, bool reverse, Error& e,
                  const std::shared_ptr<Document>& pending = {}) {
    const auto& from = reverse ? change.after : change.before;
    const auto& to = reverse ? change.before : change.after;
    const auto* old_files = from ? &*from : nullptr;
    const auto* new_files = to ? &*to : nullptr;
    if (e) {
        e.message = "Caliper published " + new_files->id + " and could not remove " + old_files->id + ". " + e.message;
        if (owner.options.on_instrument_warning) owner.options.on_instrument_warning(e.message);
        else std::fprintf(stderr, "%s\n", e.message.c_str());
        return;
    }
    // The state follows the open document first. A state of an instrument that is not open follows the files.
    if (pending || owner.doc) {
        if (!pending) owner.edit_document();
        const auto& doc = pending ? pending : owner.doc;
        const std::string key = owner.working_key(*doc), shown = owner.displayed_key(*doc);
        update_home(doc->instrument_id, doc->path, doc->id, change.detached_doc, old_files, new_files);
        owner.move_instrument_state(key, owner.working_key(*doc));
        update_home(doc->displayed_instrument_id, doc->displayed_path, doc->id, change.detached_display, old_files, new_files);
        owner.move_instrument_state(shown, owner.displayed_key(*doc));
    }
    if (!old_files) return;
    if (new_files) owner.move_instrument_state(old_files->id, new_files->id);
    else owner.drop_instrument_state(old_files->id);
}

}  // namespace

namespace {
// What the worker part of a file record gives to its drain part.
struct ReplayedFiles {
    InstrumentChange change;
    Error error;  // A rename that is half published still changes the document.
    std::map<std::string, std::int64_t> depths;
};
}  // namespace

void Session::Impl::bind_instrument_undo() {
    // The replay writes files under the workspace file lock, thus it runs
    // on a worker and excludes each other use of the workspace files. The
    // worker part owns its inputs: the workspace path and the scope flag are
    // values. The drain part is the only one that touches the session.
    const auto claims = ResourceClaims{}.with(Resource::workspace_files, ClaimMode::exclusive);
    registry->bind_undo(kInstrumentFiles, valid_instrument_files, claims,
        [root = ws(), scope = options.scope_instrument_evaluations](const json& fields, bool undo,
                                                                    JobControl& control, StoreWriter*) -> UndoWorked {
            std::error_code ec;
            caliper_workspace::WorkspaceLock workspace_lock(root, ec, {}, true, &control);
            if (ec) return {Error(caliper_codes::kSessionIo, "The workspace could not be locked: " + ec.message()), {}};
            InstrumentChange change{read_saved(fields.at("before")), read_saved(fields.at("after")),
                                    fields.at("detached_doc").get<std::uint64_t>(),
                                    fields.at("detached_display").get<std::uint64_t>()};
            // File publication is the first change that a second party can see.
            if (!control.commit()) return {Error(caliper_codes::kCommandCancelled, "The job was cancelled."), {}};
            bool published = false;
            Error error = write_change(root, change, undo, true, published);
            if (error && !published) return {error, {}};
            return {error, ReplayedFiles{std::move(change), error, saved_history_depths(root.u8string(), scope)}};
        },
        [this](json& kept, bool undo, std::any& data, std::shared_ptr<Document>& pending) -> Error {
            auto& replayed = std::any_cast<ReplayedFiles&>(data);
            std::lock_guard<std::mutex> lock(doc_mutex);
            apply_change(*this, replayed.change, undo, replayed.error, pending);
            saved_instruments_changed(std::move(replayed.depths));
            if (replayed.error) return replayed.error;
            kept["detached_doc"] = replayed.change.detached_doc;
            kept["detached_display"] = replayed.change.detached_display;
            return {};
        });
}

CommandOutput Session::Impl::instrument_file_command(const CommandContext& ctx) {
    auto gather = [](const DrainToken&, Impl& owner, const CommandContext& request) {
        const auto& inv = request.invocation;
        const bool copy = inv.name == "instrument.copy";
        const bool remove = inv.name == "instrument.remove";
        auto digest = request.approved_digest ? std::make_optional(*request.approved_digest) : std::nullopt;
        return std::make_tuple(
            owner.ws(), copy, remove,
            str_arg(inv.args, copy ? cmd::InstrumentCopyArgs::kFrom : cmd::InstrumentRenameArgs::kId),
            str_arg(inv.args, copy ? cmd::InstrumentCopyArgs::kId : cmd::InstrumentRenameArgs::kTo), digest, inv.origin,
            owner.options.scope_instrument_evaluations, str_arg(inv.args, cmd::InstrumentCopyArgs::kTitle),
            owner.checks);
    };
    auto work = [](auto inputs, JobControl& control) -> CommandJobs::Reply {
        auto [root, copy, remove, source, target, digest, origin, scope, title, checks] = std::move(inputs);
        std::error_code ec;
        caliper_workspace::WorkspaceLock workspace_lock(root, ec, {}, true, &control);
        if (ec) return fail(caliper_codes::kSessionIo, "The workspace could not be locked: " + ec.message());
        if (!copy)
            if (Error e = writable_instrument(root, source)) return CommandOutput::fail(e);
        SavedInstrument saved;
        if (Error e = read_instrument_files(root, source, saved)) return CommandOutput::fail(e);
        if (!user_origin(origin) && (!digest || *digest != instrument_digest(saved)))
            return fail(caliper_codes::kHistoryConflict, "The saved instrument differs from the approved files.");
        InstrumentChange change;
        if (!remove) {
            change.after = saved;
            if (Error e = retarget_instrument(checks, *change.after, target, copy, title))
                return CommandOutput::fail(e);
        }
        if (!copy) change.before = std::move(saved);
        if (!control.commit()) return CommandOutput{};  // File publication can detach the source.
        bool published = false;
        Error error = write_change(root, change, false, false, published);
        if (error && !published) return CommandOutput::fail(error);
        CommandJobs::Reply out = error ? CommandOutput::fail(error) : CommandOutput::ok({{"id", remove ? source : target}});
        out.apply = [change = std::move(change),
                     depths = saved_history_depths(root.u8string(), scope)](const DrainToken&, Session::Impl& owner, CommandOutput& result) mutable {
            std::lock_guard<std::mutex> lock(owner.doc_mutex);
            // A partially published rename also needs a warning and a rescan.
            apply_change(owner, change, false, result.error);
            owner.saved_instruments_changed(std::move(depths));
            if (!result.error)
                result.undo = {kInstrumentFiles, {{"before", saved_fields(change.before)}, {"after", saved_fields(change.after)},
                                                   {"detached_doc", change.detached_doc}, {"detached_display", change.detached_display}}};
        };
        return out;
    };
    return jobs->prepare(*ctx.drain, ctx, gather, work);
}

}  // namespace caliper_builder
