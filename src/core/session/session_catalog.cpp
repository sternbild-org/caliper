// session_catalog.cpp: catalog, data query/import, and loader command handlers
// of Session::Impl (session_internal.h).
#include "protocol/caliper_codes.gen.h"
#include <core/command_keys.gen.h>
#include "core/session/session_internal.h"

#include <algorithm>
#include <limits>
#include <set>

namespace caliper_builder {

namespace {

namespace fs = std::filesystem;
using nlohmann::json;
using namespace session_detail;
using namespace session_internal;

constexpr char kLoaderCreate[] = "loader_create";
constexpr char kLoaderUpdate[] = "loader_update";
constexpr char kLoaderDelete[] = "loader_delete";

LoaderParse read_recorded_recipe(const std::string& id, const json& recipe) {
    LoaderParse parsed = parse_loader(recipe.get_ref<const std::string&>());
    if (!parsed.error && parsed.loader.id != id)
        parsed.error = Error(caliper_codes::kLoaderIdMismatch, "The saved recipe names a different loader.", id);
    return parsed;
}

bool valid_loader_create(const json& fields) {
    const auto& loaders = fields.at("loaders").get_ref<const json::array_t&>();
    if (fields.size() != 1 || loaders.empty()) return false;
    std::set<std::string> ids;
    for (const auto& loader : loaders) {
        const auto& id = loader.at("id").get_ref<const std::string&>();
        if (loader.size() != 3 || !ids.insert(id).second || !loader.at("ran").is_boolean() ||
            read_recorded_recipe(id, loader.at("recipe")).error) return false;
    }
    return true;
}

bool valid_loader_update(const json& fields) {
    const auto& id = fields.at("id").get_ref<const std::string&>();
    return fields.size() == 4 && fields.at("run").is_boolean() && !read_recorded_recipe(id, fields.at("before")).error &&
           !read_recorded_recipe(id, fields.at("after")).error;
}

bool valid_loader_delete(const json& fields) {
    const auto& id = fields.at("id").get_ref<const std::string&>();
    return fields.size() == 2 && !read_recorded_recipe(id, fields.at("recipe")).error;
}

}  // namespace

// Save and run recipes on the store. Only the reply may touch the catalog
// revision and the session's map of elapsed times.
struct Session::Impl::LoaderWork {
    StoreWriter* store;  // The one writer, which the job holds with its claim.
    std::string workspace;
    bool allow_python;
    JobControl* control;
    using Elapsed = std::map<std::string, double>;
    Elapsed elapsed;
    bool replay_run_failed = false;

    // Only a published change supplies a new catalog. Each reply takes
    // its records and outputs from the writer that made the change.
    struct Update {
        Elapsed elapsed;
        std::shared_ptr<const LoaderCatalog> catalog;

        explicit Update(StoreWriter& writer) : catalog(std::make_shared<const LoaderCatalog>(
            writer.list(), writer.sources())) {}

        void apply(Impl& owner) const {
            for (const auto& [id, ms] : elapsed) owner.last_elapsed[id] = ms;
            owner.provider->publish(catalog);
        }
    };
    Update update() {
        Update result(*store);
        result.elapsed = std::move(elapsed);
        return result;
    }

    RunResult run_loader(const std::string& id, bool allow, double* elapsed_ms = nullptr);
    RunResult save_loader(const Loader& loader, bool run);
    Error check_loader_input(const Loader& l, CommandOrigin origin);
    CommandOutput loader_start(const CommandInvocation& inv);
    CommandOutput loader_create(const CommandInvocation& inv);
    CommandOutput loader_update(const CommandInvocation& inv);
    CommandOutput loader_delete(const CommandInvocation& inv);
    CommandOutput data_import(const CommandInvocation& inv);
    // The worker parts of the history records. Each checks its record
    // against the store first and commits before its first write.
    Error replay_create(const json& fields, bool undo);
    Error replay_update(const json& fields, bool undo);
    Error replay_delete(const json& fields, bool undo);
    Error commit(bool undo) {
        if (!control->commit()) return Error(caliper_codes::kCommandCancelled, "The job was cancelled.");
        return undo ? Error{} : store->begin_step();
    }
    Error replay_save(const Loader& loader, bool run) {
        if (Error e = store->save(loader)) return e;
        // The recorded run does not authorize another execution of a script.
        if (!run || loader.reader == ReaderKind::python) return {};
        Error e = run_loader(loader.id, false).error;
        replay_run_failed = !e.ok();
        return e;
    }
};

CommandOutput Session::Impl::loader_job(const CommandContext& ctx,
        CommandOutput (LoaderWork::*operation)(const CommandInvocation&), bool allow_python) {
    auto gather = [](const DrainToken&, Impl& owner, const CommandContext& request, auto operation, bool allow_python) {
        return std::make_tuple(CommandJobs::WriterSlot{}, owner.workspace, request.invocation, operation, allow_python);
    };
    return jobs->prepare(*ctx.drain, ctx, gather, [](auto& values, JobControl& control) -> CommandJobs::Reply {
        auto& [writer, root, inv, run, python] = values;
        LoaderWork work{&writer.value(), std::move(root), python, &control, {}};
        CommandJobs::Reply out = (work.*run)(inv);
        out.apply = [update = work.update()](const DrainToken&, Session::Impl& owner, CommandOutput&) {
            update.apply(owner);
        };
        return out;
    }, operation, allow_python);
}

// Checks the input path of a loader for its origin, and grants a path
// outside the workspace that the person named.
Error Session::Impl::LoaderWork::check_loader_input(const Loader& l, CommandOrigin origin) {
    const fs::path pattern = fs::u8path(l.path);
    if (!pattern.is_absolute()) return {};  // inside the workspace; the store refuses `..` and escapes
    const auto [fixed, wildcard] = fixed_part(pattern);
    std::error_code ec;
    const fs::path canonical = fs::weakly_canonical(fixed, ec);
    if (ec) return Error(caliper_codes::kLoaderPathRefused, "The input path cannot be resolved.", "input.path");
    const std::string c = canonical.u8string();
    if (path_within(c, workspace)) return {};
    const AllowedRoots roots{workspace, store->granted_folders(), store->granted_files()};
    if (path_allowed(c, roots)) return {};
    if (!user_origin(origin))
        return Error(caliper_codes::kLoaderPathRefused,
                     "The input path lies outside the workspace and outside every file and folder the person "
                     "granted; only the person can add one, by dropping it on Caliper.",
                     "input.path");
    (void)wildcard;  // a glob grants its fixed folder; a plain path grants the file or folder itself
    if (Error e = store->grant(c)) return Error(caliper_codes::kLoaderPathRefused, e.message, "input.path");
    return {};
}

Error Session::Impl::loader_save_error(Error e) {
    if (e.code == caliper_codes::kLoaderPathNotAllowed) e.code = caliper_codes::kLoaderPathRefused;
    return e;
}

json Session::Impl::run_outputs(const RunResult& r) {
    json outputs = json::array();
    for (const LoadedSource& s : r.sources) outputs.push_back(s.id);
    return outputs;
}

// Runs a loader and records how long it took.
// A Python loader's script runs only with `allow`.
RunResult Session::Impl::LoaderWork::run_loader(const std::string& id, bool allow, double* elapsed_ms) {
    const auto t0 = std::chrono::steady_clock::now();
    RunOptions options;
    options.allow_python = allow;
    options.control = control;
    RunResult r = store->run(id, options);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    elapsed[id] = ms;
    if (elapsed_ms) *elapsed_ms = ms;
    return r;
}

// ---- catalog and data ------------------------------------------------------

CommandOutput Session::Impl::catalog_list(const CommandContext& ctx) {
    const json& a = ctx.invocation.args;
    CatalogFilter f;
    if (a.contains(cmd::CatalogListArgs::kKind))
        f.kind = catalog_kind_from_name(str_arg(a, cmd::CatalogListArgs::kKind));
    f.prefix = str_arg(a, cmd::CatalogListArgs::kPrefix);
    f.limit = static_cast<std::size_t>(int_arg(a, cmd::CatalogListArgs::kLimit, cmd::CatalogListArgs::kLimitDefault));
    CatalogMergedList r = catalog->list(f);
    if (r.error) return CommandOutput::fail(r.error);
    json entries = json::array();
    for (const auto& e : r.entries) entries.push_back(catalog_entry_to_json(e));
    return CommandOutput::ok({{cmd::CatalogListResult::kEntries, std::move(entries)},
                              {cmd::CatalogListResult::kTruncated, r.truncated},
                              {cmd::CatalogListResult::kWarnings, r.warnings}});
}

CommandOutput Session::Impl::catalog_describe(const CommandContext& ctx) {
    const std::string id = str_arg(ctx.invocation.args, "id");
    CatalogDescribeResult r = catalog->describe(id);
    if (r.error) return CommandOutput::fail(r.error);
    if (!r.entry)
        return fail(caliper_codes::kCatalogNotFound, "The catalog has no source " + id + "; catalog.list shows them.",
                    "args.id");
    return CommandOutput::ok({{"entry", catalog_entry_to_json(*r.entry)}});
}

CommandOutput Session::Impl::catalog_sample(const CommandContext& ctx) {
    auto gather = [](const DrainToken&, Impl& owner, const CommandContext& request) {
        const json& a = request.invocation.args;
        CatalogSampleRequest sample;
        sample.limit =
            static_cast<std::size_t>(int_arg(a, cmd::CatalogSampleArgs::kLimit, cmd::CatalogSampleArgs::kLimitDefault));
        sample.start = int_list_arg(a, cmd::CatalogSampleArgs::kStart);
        sample.count = int_list_arg(a, cmd::CatalogSampleArgs::kCount);
        return std::make_tuple(std::shared_ptr<const Catalog>(owner.catalog), str_arg(a, cmd::CatalogSampleArgs::kId),
                               std::move(sample), owner.provider->snapshot());
    };
    return jobs->prepare(*ctx.drain, ctx, gather, [](auto values, JobControl&) -> CommandJobs::Reply {
        auto [catalog, id, request, inputs] = std::move(values);
        CatalogSampleResult sample = catalog->sample(id, request);
        if (sample.error) return CommandOutput::fail(sample.error);
        CommandJobs::Reply reply = CommandOutput::ok(catalog_sample_to_json(sample.sample));
        if (inputs->entries.count(id)) {
            reply.apply = [inputs = std::move(inputs)](const DrainToken&, Impl& owner, CommandOutput& out) {
                if (inputs != owner.provider->snapshot())
                    out = fail(caliper_codes::kCatalogProviderFailed, "The loader catalog changed during the sample.", "id");
            };
        }
        return reply;
    });
}

CommandOutput Session::Impl::data_query(const CommandContext& ctx) {
    const json& a = ctx.invocation.args;
    const std::uint64_t cursor =
        static_cast<std::uint64_t>(std::max<std::int64_t>(0, int_arg(a, cmd::DataQueryArgs::kCursor, 0)));
    const std::uint64_t limit =
        static_cast<std::uint64_t>(std::max<std::int64_t>(1, int_arg(a, cmd::DataQueryArgs::kLimit, 1000)));
    const std::uint32_t timeout_ms =
        a.contains(cmd::DataQueryArgs::kTimeoutMs)
            ? static_cast<std::uint32_t>(std::clamp<std::int64_t>(
                  int_arg(a, cmd::DataQueryArgs::kTimeoutMs, 0), 0,
                  static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max())))
            : default_query_silence_ms();
    auto gather = [](const DrainToken&, Impl& owner, const CommandContext& request, auto limit, auto timeout,
                     auto cursor) {
        return std::make_tuple(owner.store->read_handle(), str_arg(request.invocation.args, cmd::DataQueryArgs::kSql),
                               limit, timeout, cursor);
    };
    return jobs->prepare(*ctx.drain, ctx, gather, [](auto values, JobControl& control) -> CommandJobs::Reply {
        auto [source, sql, count, timeout, cursor] = std::move(values);
        QueryResult q = source.query(sql, count, timeout, cursor, &control);
        if (q.error) {
            Error e = q.error;
            if (e.code == caliper_codes::kLoaderSqlNotSelect) e.code = caliper_codes::kDataNotSelect;
            else if (e.code == caliper_codes::kQueryTimeout) e.code = caliper_codes::kDataTimeout;
            else if (e.code == caliper_codes::kLoaderSql || e.code == caliper_codes::kLoaderPathNotAllowed)
                e.code = caliper_codes::kDataSqlError;
            else e.code = caliper_codes::kDataUnavailable;
            e.where = "args.sql";
            return CommandOutput::fail(e);
        }
        fix_nonfinite(q);
        json columns = json::array();
        for (const auto& c : q.columns) columns.push_back(c.to_json());
        json rows = json::array();
        std::size_t bytes = 0;
        for (auto& row : q.rows) {
            if (control.cancelled()) break;
            bytes += row.dump(-1, ' ', false, json::error_handler_t::replace).size() + 1;
            if (!rows.empty() && bytes > kMaxQueryJson) break;
            rows.push_back(std::move(row));
        }
        const std::uint64_t returned = static_cast<std::uint64_t>(rows.size());
        const bool truncated = q.total_rows > cursor && returned < (q.total_rows - cursor);
        const json next_cursor_json = truncated ? json(cursor + returned) : json(nullptr);
        return CommandOutput::ok({{"columns", std::move(columns)},
                                  {"rows", std::move(rows)},
                                  {"total_rows", q.total_rows},
                                  {"next_cursor", next_cursor_json},
                                  {"truncated", truncated},
                                  {"elapsed_ms", q.elapsed_ms}});
    }, limit, timeout_ms, cursor);
}

// The undo of commands that created loaders: deletes them if their recipes
// are unchanged; the redo saves them again and runs those that ran.
UndoRecord Session::Impl::made_loaders_undo(std::vector<MadeLoader> made) {
    json loaders = json::array();
    for (auto& m : made)
        loaders.push_back({{"id", std::move(m.id)}, {"recipe", std::move(m.recipe)}, {"ran", m.ran}});
    return {kLoaderCreate, {{"loaders", std::move(loaders)}}};
}

CommandOutput Session::Impl::data_import(const CommandContext& ctx) {
    return loader_job(ctx, &LoaderWork::data_import, false);
}

CommandOutput Session::Impl::LoaderWork::data_import(const CommandInvocation& inv) {
    const json& a = inv.args;
    const bool run = bool_arg(a, cmd::DataImportArgs::kRun, true);
    const bool user = user_origin(inv.origin);
    json refused = json::array();
    std::vector<std::string> accepted;
    std::vector<std::string> given;
    for (const auto& item : a[cmd::DataImportArgs::kPaths]) {
        if (control->cancelled()) return {};
        const std::string p = item.get<std::string>();
        fs::path path = fs::u8path(p);
        if (!path.is_absolute()) path = fs::u8path(workspace) / path;
        std::error_code ec;
        const fs::path canonical = fs::canonical(path, ec);
        if (ec || !fs::is_regular_file(canonical, ec)) {
            refused.push_back({{cmd::DataImportResult::kPath, p},
                               {cmd::DataImportResult::kCode, caliper_codes::kLoaderIo},
                               {cmd::DataImportResult::kMessage, "The path is not a readable file."}});
            continue;
        }
        if (!user && !path_within(canonical.u8string(), workspace)) {
            refused.push_back({{cmd::DataImportResult::kPath, p},
                               {cmd::DataImportResult::kCode, caliper_codes::kLoaderPathRefused},
                               {cmd::DataImportResult::kMessage,
                                "Only the person can import a file from outside the workspace, by dropping it on "
                                "Caliper or picking it in a file dialog; an agent imports files inside the workspace."}});
            continue;
        }
        accepted.push_back(path.u8string());
        given.push_back(p);
    }
    // Permission grants and recipe files form the first external change.
    if (!control->commit()) return {};
    const auto items = store->import_files(accepted, user);
    json loaders = json::array();
    std::vector<MadeLoader> made;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        if (item.error) {
            refused.push_back({{cmd::DataImportResult::kPath, given[i]},
                               {cmd::DataImportResult::kCode, loader_save_error(item.error).code},
                               {cmd::DataImportResult::kMessage, item.error.message}});
            continue;
        }
        StoreWriter::LoaderGet got = store->get(item.loader_id);
        MadeLoader m{item.loader_id, got.record.recipe, false};
        json outputs = json::array();
        const bool python = got.loader.reader && *got.loader.reader == ReaderKind::python;
        if (run && !python) {
            RunResult r = run_loader(item.loader_id, false);
            m.ran = !r.error;
            outputs = run_outputs(r);
        }
        loaders.push_back({{cmd::DataImportResult::kId, item.loader_id},
                           {cmd::DataImportResult::kPath, got.loader.path},
                           {cmd::DataImportResult::kReader, reader_text(got.loader)},
                           {cmd::DataImportResult::kOutputs, std::move(outputs)},
                           {cmd::DataImportResult::kRan, m.ran}});
        made.push_back(std::move(m));
    }
    json result{{cmd::DataImportResult::kLoaders, std::move(loaders)},
                {cmd::DataImportResult::kRefused, std::move(refused)}};
    if (made.empty()) return CommandOutput::ok(std::move(result));
    return CommandOutput::ok(std::move(result), made_loaders_undo(std::move(made)));
}

// ---- loaders ---------------------------------------------------------------

json Session::Impl::loader_summary(const StoreWriter::LoaderGet& got,
                                   const std::map<std::string, std::vector<std::string>>& outputs) {
    const auto& r = got.record;
    const auto it = outputs.find(r.id);
    return {{"id", r.id},
            {"title", r.title},
            {"reader", got.error ? std::string() : reader_text(got.loader)},
            {"path", got.error ? std::string() : got.loader.path},
            {"status", loader_status(r.last_status)},
            {"outputs", it == outputs.end() ? json::array() : json(it->second)},
            {"updated_at", r.updated_at.empty() ? json(nullptr) : json(r.updated_at)}};
}

CommandOutput Session::Impl::loader_list(const CommandContext&) {
    const auto current = provider->snapshot();
    json loaders = json::array();
    for (const auto& [id, got] : current->loaders) loaders.push_back(loader_summary(got, current->outputs));
    return CommandOutput::ok({{"loaders", std::move(loaders)}});
}

CommandOutput Session::Impl::loader_describe(const CommandContext& ctx) {
    const std::string id = str_arg(ctx.invocation.args, "id");
    const auto current = provider->snapshot();
    const auto it = current->loaders.find(id);
    if (it == current->loaders.end())
        return fail(caliper_codes::kLoaderNotFound, "There is no saved loader " + id + "; loader.list shows them.",
                    "args.id");
    const auto& got = it->second;
    json out = loader_summary(got, current->outputs);
    out.erase("updated_at");
    out["text"] = got.record.recipe;
    json last_run = nullptr;
    if (!got.record.last_run_at.empty()) {
        const auto t = last_elapsed.find(id);
        last_run = {{"at", got.record.last_run_at},
                    {"ok", got.record.last_status == "ok"},
                    {"error", got.record.last_error_code.empty() ? json(nullptr) : json(got.record.last_error_code)},
                    {"elapsed_ms", t == last_elapsed.end() ? json(nullptr) : json(t->second)}};
    }
    out["last_run"] = std::move(last_run);
    return CommandOutput::ok(std::move(out));
}

// Keep the original recipe in place until the run succeeds. Parsing and
// saving it again would lose hand edits, or the entire text if it is invalid.
RunResult Session::Impl::LoaderWork::save_loader(const Loader& loader, bool run) {
    RunResult result;
    if (run && (result.error = store->begin_step())) return result;
    result.error = loader_save_error(store->save(loader));
    if (!run) return result;

    if (!result.error) result = run_loader(loader.id, allow_python);
    auto step = store->finish_step(!result.error);
    if (!step.committed) elapsed.erase(loader.id);
    if (step.error) {
        if (result.error) {
            step.error.message += " Rollback of loader " + loader.id + " failed after " +
                                  result.error.code + " (" + result.error.message + ").";
            if (step.error.where.empty()) step.error.where = loader.id;
        }
        result.error = std::move(step.error);
    }
    return result;
}

CommandOutput Session::Impl::loader_create(const CommandContext& ctx) {
    return loader_job(ctx, &LoaderWork::loader_create, bool_arg(ctx.invocation.args, "run", false) && python_approved(ctx.invocation));
}

CommandOutput Session::Impl::LoaderWork::loader_create(const CommandInvocation& inv) {
    const json& a = inv.args;
    LoaderParse parsed = parse_loader(str_arg(a, cmd::LoaderCreateArgs::kText));
    if (parsed.error)
        return fail(caliper_codes::kLoaderInvalid, parsed.error.message + " (" + parsed.error.code + ")",
                    parsed.error.where.empty() ? "args.text" : "args.text " + parsed.error.where);
    const Loader& l = parsed.loader;
    if (store->get(l.id).error.code != caliper_codes::kLoaderNotFound)
        return fail(caliper_codes::kLoaderExists,
                    "A loader " + l.id + " exists already; loader.update changes it.", "args.text");
    if (!control->commit()) return {};  // Grant and save can both write files.
    if (Error e = check_loader_input(l, inv.origin)) return CommandOutput::fail(e);
    const bool run = bool_arg(a, cmd::LoaderCreateArgs::kRun, false);
    const auto saved = save_loader(l, run);
    if (saved.error) return CommandOutput::fail(saved.error);
    MadeLoader m{l.id, store->get(l.id).record.recipe, run};
    return CommandOutput::ok({{"id", l.id}, {"outputs", run_outputs(saved)}}, made_loaders_undo({m}));
}

CommandOutput Session::Impl::loader_update(const CommandContext& ctx) {
    return loader_job(ctx, &LoaderWork::loader_update, bool_arg(ctx.invocation.args, "run", false) && python_approved(ctx.invocation));
}

CommandOutput Session::Impl::LoaderWork::loader_update(const CommandInvocation& inv) {
    const json& a = inv.args;
    const std::string id = str_arg(a, cmd::LoaderUpdateArgs::kId);
    LoaderStore::LoaderGet before = store->get(id);
    if (before.error.code == caliper_codes::kLoaderNotFound)
        return fail(caliper_codes::kLoaderNotFound, "There is no saved loader " + id + "; loader.list shows them.",
                    "args.id");
    LoaderParse parsed = parse_loader(str_arg(a, cmd::LoaderUpdateArgs::kText));
    if (parsed.error)
        return fail(caliper_codes::kLoaderInvalid, parsed.error.message + " (" + parsed.error.code + ")",
                    parsed.error.where.empty() ? "args.text" : "args.text " + parsed.error.where);
    if (parsed.loader.id != id)
        return fail(caliper_codes::kLoaderIdMismatch,
                    "The recipe's [loader] id is " + parsed.loader.id + ", not " + id + ".", "args.text");
    if (!control->commit()) return {};  // A grant can precede the recipe write.
    if (Error e = check_loader_input(parsed.loader, inv.origin)) return CommandOutput::fail(e);
    const bool run = bool_arg(a, cmd::LoaderUpdateArgs::kRun, false);
    const auto saved = save_loader(parsed.loader, run);
    if (saved.error) return CommandOutput::fail(saved.error);
    json result{{"id", id}, {"outputs", run_outputs(saved)}};
    if (before.error) return CommandOutput::ok(std::move(result));  // Undo cannot save an invalid recipe.
    const auto now = store->get(id).record.recipe;
    return CommandOutput::ok(std::move(result), {kLoaderUpdate, {{"id", id}, {"before", before.record.recipe},
                                                                 {"after", now}, {"run", run}}});
}

CommandOutput Session::Impl::loader_run(const CommandContext& ctx) {
    return loader_job(ctx, &LoaderWork::loader_start, python_approved(ctx.invocation));
}

CommandOutput Session::Impl::LoaderWork::loader_start(const CommandInvocation& inv) {
    const std::string id = str_arg(inv.args, "id");
    double ms = 0;
    RunResult r = run_loader(id, allow_python, &ms);
    if (r.error) {
        Error e = r.error;
        if (e.code == caliper_codes::kLoaderNotFound) e.where = "args.id";
        return CommandOutput::fail(e);
    }
    json outputs = json::array();
    for (const LoadedSource& s : r.sources)
        outputs.push_back({{"id", s.id},
                           {"rows", s.rows ? json(*s.rows) : json(nullptr)},
                           {"shape", s.shape ? json(*s.shape) : json(nullptr)}});
    return CommandOutput::ok({{"id", id}, {"outputs", std::move(outputs)}, {"elapsed_ms", ms}});
}

CommandOutput Session::Impl::loader_delete(const CommandContext& ctx) {
    if (bool_arg(ctx.invocation.args, "keep_outputs", false))
        return fail(caliper_codes::kLoaderUnsupported,
                    "Keeping the outputs of a deleted loader is not available yet; delete it without keep_outputs, "
                    "or keep the loader.",
                    "args.keep_outputs");
    // The deletion runs a transaction and removes files, thus it is a job.
    return loader_job(ctx, &LoaderWork::loader_delete, false);
}

CommandOutput Session::Impl::LoaderWork::loader_delete(const CommandInvocation& inv) {
    const std::string id = str_arg(inv.args, "id");
    LoaderStore::LoaderGet got = store->get(id);
    if (got.error.code == caliper_codes::kLoaderNotFound)
        return fail(caliper_codes::kLoaderNotFound, "There is no saved loader " + id + "; loader.list shows them.",
                    "args.id");
    json removed = json::array();
    for (const LoadedSource& s : store->sources_of(id)) removed.push_back(s.id);
    const std::string recipe = got.record.recipe;
    if (!control->commit()) return {};  // The removal deletes rows and files.
    if (Error e = store->remove(id)) return CommandOutput::fail(e);
    json result{{"id", id}, {"removed", std::move(removed)}};
    if (got.error) return CommandOutput::ok(std::move(result));  // a broken recipe cannot be saved back
    return CommandOutput::ok(std::move(result), {kLoaderDelete, {{"id", id}, {"recipe", recipe}}});
}

Error Session::Impl::LoaderWork::replay_create(const json& fields, bool undo) {
    const auto& loaders = fields.at("loaders").get_ref<const json::array_t&>();
    std::vector<std::pair<Loader, bool>> restore;
    for (const auto& loader : loaders) {
        const auto& id = loader.at("id").get_ref<const std::string&>();
        const auto got = store->get(id);
        const bool missing = got.error.code == caliper_codes::kLoaderNotFound;
        if (undo) {
            if (missing || got.record.recipe != loader.at("recipe"))
                return Error(caliper_codes::kHistoryConflict, "The loader " + id + " changed since it was created.", id);
        } else {
            if (!missing) return Error(caliper_codes::kHistoryConflict, "A loader " + id + " exists again.", id);
            LoaderParse parsed = read_recorded_recipe(id, loader.at("recipe"));
            if (parsed.error) return parsed.error;
            restore.emplace_back(std::move(parsed.loader), loader.at("ran").get<bool>());
        }
    }
    if (Error e = commit(undo)) return e;
    if (undo) {
        for (const auto& loader : loaders)
            if (Error e = store->remove(loader.at("id").get_ref<const std::string&>())) return e;
    } else {
        for (const auto& [loader, ran] : restore)
            if (Error e = replay_save(loader, ran)) return e;
    }
    return {};
}

Error Session::Impl::LoaderWork::replay_update(const json& fields, bool undo) {
    const auto& id = fields.at("id").get_ref<const std::string&>();
    if (store->get(id).record.recipe != fields.at(undo ? "after" : "before")) {
        const char* change = undo ? " changed since it was updated." : " changed since its update was undone.";
        return Error(caliper_codes::kHistoryConflict, "The loader " + id + change, id);
    }
    LoaderParse parsed = read_recorded_recipe(id, fields.at(undo ? "before" : "after"));
    if (parsed.error) return parsed.error;
    if (Error e = commit(undo)) return e;
    return replay_save(parsed.loader, !undo && fields.at("run").get<bool>());
}

Error Session::Impl::LoaderWork::replay_delete(const json& fields, bool undo) {
    const auto& id = fields.at("id").get_ref<const std::string&>();
    const auto& recipe = fields.at("recipe");
    const auto got = store->get(id);
    if (undo) {
        if (got.error.code != caliper_codes::kLoaderNotFound)
            return Error(caliper_codes::kHistoryConflict, "A loader " + id + " exists again.", id);
        LoaderParse parsed = read_recorded_recipe(id, recipe);
        if (parsed.error) return parsed.error;
        if (Error e = commit(undo)) return e;
        return store->save(parsed.loader);
    }
    if (got.error.code == caliper_codes::kLoaderNotFound || got.record.recipe != recipe)
        return Error(caliper_codes::kHistoryConflict, "The loader " + id + " changed since its deletion was undone.", id);
    if (Error e = commit(undo)) return e;
    return store->remove(id);
}

void Session::Impl::bind_loader_undo() {
    // The replay of a loader record saves, removes or runs a loader. Thus
    // it runs on a worker and holds the one writer of the loader store.
    const auto claims = ResourceClaims{}.with(Resource::store_writer, ClaimMode::exclusive);
    // The worker part owns its inputs: the workspace path and the operation
    // are values, and the writer is the handle of the claim. The drain part
    // is the only one that touches the session.
    const UndoApply apply = [this](json&, bool, std::any& data, std::shared_ptr<Document>& pending) -> Error {
        std::any_cast<const LoaderWork::Update&>(data).apply(*this);
        if (pending) {
            std::lock_guard<std::mutex> lock(doc_mutex);
            doc = std::move(pending);
            refresh_previews();
        }
        return {};
    };
    const FinishRedo finish = [](StoreWriter* writer, bool publish, const std::vector<std::any>& runs) -> UndoWorked {
        auto result = writer->finish_step(publish);
        if (!result.committed) return {std::move(result.error), {}};
        LoaderWork::Update update(*writer);
        for (const auto& run : runs)
            for (const auto& [id, ms] : std::any_cast<const LoaderWork::Elapsed&>(run)) update.elapsed[id] = ms;
        return {std::move(result.error), std::move(update)};
    };
    const auto bind = [&](const char* kind, CommandRegistry::UndoValidator valid,
                          Error (LoaderWork::*part)(const json&, bool)) {
        registry->bind_undo(kind, std::move(valid), claims,
            [root = workspace, part](const json& fields, bool undo, JobControl& control, StoreWriter* writer) {
                if (!writer) throw std::logic_error("The loader record requires the store writer.");
                LoaderWork work{writer, root, false, &control, {}};
                UndoWorked worked;
                worked.error = (work.*part)(fields, undo);
                if (!undo) {
                    worked.keep_redo = work.replay_run_failed;
                    if (!worked.error) worked.data = std::move(work.elapsed);
                } else if (worked.error.code != caliper_codes::kCommandCancelled) {
                    // An undo can have changed the store before its fault.
                    worked.data = work.update();
                }
                return worked;
            }, apply, finish);
    };
    bind(kLoaderCreate, valid_loader_create, &LoaderWork::replay_create);
    bind(kLoaderUpdate, valid_loader_update, &LoaderWork::replay_update);
    bind(kLoaderDelete, valid_loader_delete, &LoaderWork::replay_delete);
}

}  // namespace caliper_builder
