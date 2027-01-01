#include "runtime/interface_engine/luau_checks.h"
#include "app/builder/demo_open.h"
#include "app/builder/demo_files.h"
#include "core/jobs/job_control.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "core/workspace/workspace_files.h"
#include "protocol/base/sha256.h"

#include <core/blueprint/format.h>
#include <compute/programs/sandbox.h>
#include <core/session/piece_commands.h>

#include <algorithm>
#include <filesystem>
#include <stdexcept>
#include <utility>

namespace caliper_host {
namespace cb = caliper_builder;
namespace fs = std::filesystem;
using nlohmann::json;

namespace {
void replace_all(std::string& text, const std::string& from, const std::string& to) {
    std::size_t at = 0;
    while ((at = text.find(from, at)) != std::string::npos) {
        text.replace(at, from.size(), to);
        at += to.size();
    }
}
}  // namespace

JobSystem::Submission DemoPreparation::start(JobSystem& jobs, const BuiltInDemo& demo, const std::string& root,
                                              const std::string& instrument, const std::string& stream,
                                              bool mnist_script) {
    instrument_ = instrument;
    stream_ = stream;
    mnist_script_ = mnist_script;
    if (opening() && demo_id_ == demo.id) return {job_, {}};
    discard(jobs);
    auto result = std::make_shared<PreparedDemo>();
    // A worker exception or a cleared tray entry must never publish a partial result.
    result->error = "The demo files could not be prepared.";
    result->demo = demo;
    auto prepare = [result, root](cb::JobControl* control) {
        auto note = [&](const std::string& event, const std::string& detail) {
            result->notes.emplace_back(event, detail);
        };
        auto skip = [&](const std::string& path) { note("demo update skipped", path); };
        std::string error;
        if (materialize_demo_workspace(result->demo, root, &result->workspace, &error, skip, note, control) &&
            prepare_demo_launch(result->demo, result->workspace, &result->capture, &error)) {
            result->error.clear();
            return cb::EndReason::normal;
        }
        if (control->cancelled()) {
            result->error.clear();
            result->cancelled = true;
            return cb::EndReason::cancelled;
        }
        // The host job system reports the failure in the Jobs tray.
        if (!error.empty()) result->error = std::move(error);
        throw std::runtime_error(result->error);
    };
    auto submission = jobs.submit(demo.title, HostJob{std::make_shared<cb::JobControl>(), std::move(prepare)});
    if (submission.refusal.empty()) {
        job_ = submission.id;
        demo_id_ = demo.id;
        result_ = std::move(result);
    }
    return submission;
}

const PreparedDemo* DemoPreparation::finished(const JobSystem& jobs) const {
    return opening() && !jobs.is_running(job_) ? result_.get() : nullptr;
}

std::optional<PreparedDemo> DemoPreparation::take(const JobSystem& jobs) {
    if (!finished(jobs)) return {};
    auto result = std::exchange(result_, {});
    result->instrument = std::move(instrument_);
    result->stream = std::move(stream_);
    result->mnist_script = mnist_script_;
    return std::move(*result);
}

void DemoPreparation::discard(JobSystem& jobs) {
    if (opening()) jobs.request_cancel(job_);
    result_.reset();
}

bool prepare_demo_launch(BuiltInDemo& demo, const std::string& workspace,
                         cb::blueprint::Blueprint* capture, std::string* error) {
    try {
        std::map<std::string, std::string> ids;
        for (auto& run : demo.runs) {
            for (std::string* id : {&run.id, &run.fork_id}) {
                if (id->empty()) continue;
                const std::string original = *id;
                for (int n = 1; fs::exists(fs::path(workspace) / "runs" / *id); ++n)
                    *id = original + "-" + std::to_string(n);
                ids[original] = *id;
            }
        }
        const auto& library = cb::PieceLibrary::builtin();
        std::set<std::string> captured;
        std::vector<std::string> instruments = demo.part_ids;
        for (const auto& run : demo.runs)
            for (const auto& id : run.instruments)
                if (std::find(instruments.begin(), instruments.end(), id) == instruments.end())
                    instruments.push_back(id);
        for (const auto& instrument : instruments) {
            const fs::path folder = fs::path(workspace) / "instruments" / instrument;
            for (const auto& file : fs::directory_iterator(folder)) {
                const auto manifest_path = file.path().lexically_relative(workspace);
                if (manifest_path.stem().extension() != ".caliper" || manifest_path.extension() != ".toml") continue;
                std::string manifest_text;
                if (auto ec = caliper_workspace::read_regular(workspace, manifest_path, kMaxBlueprintManifestBytes, manifest_text)) {
                    *error = "Cannot read the manifest of " + instrument + ": " + ec.message();
                    return false;
                }
                const auto manifest = parse_manifest_text(manifest_text);
                if (!manifest.ok) { *error = manifest.error; return false; }
                if (manifest.manifest.kind != InstrumentKind::Blueprint) continue;
                const auto relative = manifest_path.parent_path() / manifest.manifest.blueprint;
                std::string original;
                if (auto ec = caliper_workspace::read_regular(workspace, relative, kMaxBlueprintFileBytes, original)) {
                    *error = "Cannot read demo instrument " + instrument + ": " + ec.message();
                    return false;
                }
                std::string text = original;
                for (const auto& [from, to] : ids)
                    if (from != to) replace_all(text, "run:" + from + "/", "run:" + to + "/");
                auto parsed = cb::blueprint::parse_toml(text);
                if (!parsed.ok()) {
                    *error = "The demo instrument does not parse: " + instrument;
                    return false;
                }
                bool changed = text != original;
                for (auto& program : parsed.blueprint.programs) {
                    std::string hash;
                    if (program.piece) {
                        auto piece = cb::find_piece(library, workspace, parsed.blueprint, program.piece->from,
                                                    program.piece->name, program.piece->version);
                        if (piece.error) { *error = piece.error.message; return false; }
                        if (!demo.runs.empty()) {
                            const auto checked = cb::check_piece_json(caliper_ui::luau_checks(), cb::blueprint::to_json(piece.piece), false, nullptr);
                            if (!checked.value("ok", false)) {
                                *error = "The demo piece failed validation: " + program.piece->name + ". " + checked.dump();
                                return false;
                            }
                            changed |= program.piece->hash != piece.piece.hash;
                            program.piece->hash = piece.piece.hash;
                        }
                        if (!piece.piece.derive && !piece.piece.draw) continue;
                        hash = piece.piece.hash.substr(piece.piece.hash.find(':') + 1);
                        if (program.piece->from == cb::blueprint::PieceFrom::inline_piece &&
                            std::none_of(capture->pieces.begin(), capture->pieces.end(), [&](const auto& existing) {
                                return existing.name == piece.piece.name && existing.version == piece.piece.version;
                            }))
                            capture->pieces.push_back(piece.piece);
                    } else {
                        hash = sha256_hex(program.wgsl.data(), program.wgsl.size());
                    }
                    if (!cb::programs::check_provenance(parsed.blueprint.provenance,
                            cb::blueprint::program_target(program), hash).ok() || !captured.insert(program.id).second)
                        continue;
                    capture->programs.push_back(program);
                    const auto* panel = parsed.blueprint.find_panel(program.panel.value_or(program.output.panel));
                    if (panel && !capture->find_panel(panel->id)) capture->panels.push_back(*panel);
                }
                if (changed) {
                    if (auto ec = caliper_workspace::write_regular(workspace, relative, cb::blueprint::to_toml(parsed.blueprint))) {
                        *error = "Cannot save demo instrument " + instrument + ": " + ec.message();
                        return false;
                    }
                }
            }
        }
        return true;
    } catch (const std::exception& e) {
        *error = e.what();
        return false;
    }
}

static std::string verified_script_digest(const BuiltInDemo& demo, const std::string& workspace) {
    constexpr std::size_t kMaxScriptBytes = 1024 * 1024;
    if (!demo.demo_dir.empty() || demo.run_script.empty() || workspace.empty()) return {};
    const fs::path script = fs::u8path(demo.run_script);
    if (script.is_absolute() || script.has_root_path() || script.lexically_normal() != script) return {};
    for (const auto& part : script)
        if (part == ".." || part == ".") return {};
    std::string shipped, local;
    if (caliper_workspace::read_regular(demo.source_dir, script, kMaxScriptBytes, shipped)) return {};
    if (caliper_workspace::read_regular(workspace, script, kMaxScriptBytes, local)) return {};
    // The run starts the canonical path, which must be the script's own path in the workspace.
    std::error_code ec;
    const fs::path root = fs::canonical(fs::u8path(workspace), ec);
    if (ec) return {};
    const fs::path canonical = fs::canonical(root / script, ec);
    if (ec || canonical != root / script || shipped != local) return {};
    return sha256_hex(shipped.data(), shipped.size());
}

bool shipped_run_script_unchanged(const BuiltInDemo& demo, const std::string& workspace) {
    return !verified_script_digest(demo, workspace).empty();
}

bool is_shipped_run(const BuiltInDemo& demo, const std::string& workspace, const std::string& script,
                    const std::vector<std::string>& args) {
    return script == demo.run_script && args == demo.run_args && shipped_run_script_unchanged(demo, workspace);
}

DemoRunProof demo_run_proof(const BuiltInDemo& demo, const std::string& workspace) {
    if (!demo.demo_dir.empty() || demo.run_script.empty()) return {};
    return {demo.run_script, verified_script_digest(demo, workspace), demo.run_args};
}

void start_demo_run(const BuiltInDemo& demo, const std::string& workspace, cb::ModelRunner& runner,
                    const DemoRunProof& proof, std::string* error, std::string* started_id, std::string* selected_id) {
    if (started_id) started_id->clear();
    if (selected_id) selected_id->clear();
    if (!demo.demo_dir.empty() || demo.run_script.empty() || demo.run_script != proof.script ||
        demo.run_args != proof.args) return;
    for (const auto& run : runner.list()) {
        if (run.managed && run.script == demo.run_script && run.args == demo.run_args &&
            (run.state == "starting" || run.state == "running" || run.state == "paused")) {
            if (selected_id) *selected_id = run.id;
            return;   // the instrument shows that run, and a second one would race it
        }
    }
    if (proof.digest.empty() || verified_script_digest(demo, workspace) != proof.digest) return;
    cb::RunStartRequest request;
    request.script = demo.run_script;
    std::error_code canonical_ec;
    const fs::path root = fs::canonical(fs::u8path(workspace), canonical_ec);
    if (canonical_ec) {
        if (error) *error = "The demo workspace cannot be read: " + canonical_ec.message();
        return;
    }
    request.script_path = (root / fs::u8path(demo.run_script)).u8string();
    request.args = demo.run_args;
    request.shipped = true;
    cb::RunEntry started;
    const auto failure = runner.start(request, &started);
    if (failure && error) *error = failure.message;
    if (!failure && selected_id) *selected_id = started.id;
    if (!failure && started_id) *started_id = std::move(started.id);
}

bool DemoScriptCheck::changed(const BuiltInDemo& demo, const std::string& workspace) {
    if (!demo.demo_dir.empty() || demo.run_script.empty() || workspace.empty()) return false;
    std::error_code ec;
    if (!fs::is_directory(fs::u8path(workspace), ec)) return false;
    auto stamp = [](const fs::path& path) {
        std::error_code e;
        const auto status = fs::symlink_status(path, e);
        std::string out = std::to_string(static_cast<int>(status.type()));
        if (!e && fs::is_regular_file(status)) {
            out += ":" + std::to_string(fs::file_size(path, e));
            out += ":" + std::to_string(static_cast<long long>(fs::last_write_time(path, e).time_since_epoch().count()));
        }
        return out;
    };
    const std::string key = stamp(fs::u8path(workspace) / fs::u8path(demo.run_script)) + "|" +
                            stamp(fs::u8path(demo.source_dir) / fs::u8path(demo.run_script));
    Entry& entry = cache_[demo.id];
    if (entry.key != key) {
        entry.key = key;
        entry.changed = !shipped_run_script_unchanged(demo, workspace);
    }
    return entry.changed;
}

std::string DemoScriptCheck::notice(const BuiltInDemo& demo, const std::string& workspace, bool run_attached) {
    if (run_attached) return {};
    if (!demo.demo_dir.empty()) {
        if (demo.runs.empty() || demo.runs.front().script.empty()) return {};
        const fs::path script = fs::u8path(demo.source_dir) / fs::u8path(demo.runs.front().script);
        return std::string(kInstalledDemoNotice) + " The script is " + script.u8string() + ".";
    }
    return changed(demo, workspace) ? std::string(kDemoScriptChangedNotice) : std::string();
}

std::string DemoScriptCheck::notice_title(const BuiltInDemo& demo) {
    return demo.demo_dir.empty() ? "Demo Script Changed" : "Demo Not Started";
}

DemoRunChoice demo_run_choice(const BuiltInDemo& demo, const std::string& workspace,
                              const std::vector<cb::RunEntry>& runs, DemoScriptCheck& script_check) {
    if (!demo.demo_dir.empty() || demo.run_script.empty() || workspace.empty()) return DemoRunChoice::none;
    std::error_code ec;
    if (!fs::is_directory(fs::u8path(workspace), ec)) return DemoRunChoice::none;
    if (script_check.changed(demo, workspace)) return DemoRunChoice::none;
    // The page shows an ended run of any script, thus the control offers the demo's run again.
    const bool all_ended = std::all_of(runs.begin(), runs.end(), [](const cb::RunEntry& run) {
        return run.state == "finished" || run.state == "failed" || run.state == "stopped" || run.state == "exited";
    });
    if (!all_ended) return DemoRunChoice::none;
    return runs.empty() ? DemoRunChoice::first : DemoRunChoice::again;
}

std::string advance_demo_forks(const BuiltInDemo& demo, cb::ModelRunner& runner,
                               std::set<std::string>& attempted) {
    const auto runs = runner.list();
    for (const auto& spec : demo.runs) {
        if (spec.fork_id.empty() || attempted.count(spec.fork_id)) continue;
        for (const auto& parent : runs) {
            if (parent.id != spec.id || !parent.step || *parent.step < spec.fork_step ||
                (parent.state != "running" && parent.state != "paused" && parent.state != "finished")) continue;
            const auto id = parent.params.find("fork_id");
            const auto step = parent.params.find("fork_step");
            if (id == parent.params.end() || !id->is_string() || *id != spec.fork_id ||
                step == parent.params.end() || !step->is_number_integer() || *step != spec.fork_step) continue;
            if (std::any_of(runs.begin(), runs.end(), [&](const auto& run) { return run.id == spec.fork_id; })) {
                attempted.insert(spec.fork_id);
                continue;
            }
            cb::RunForkRequest request;
            request.parent = parent.id;
            request.id = spec.fork_id;
            request.step = spec.fork_step;
            request.require_exact_step = true;
            request.params = json::parse(spec.fork_params_json);
            for (auto& [key, value] : request.params.items()) {
                const auto approved = parent.params.find("fork_" + key);
                if (approved == parent.params.end()) return "The approved run has no fork parameter " + key + ".";
                value = *approved;
            }
            cb::RunEntry started;
            const auto error = runner.fork(request, &started);
            // The step notification can arrive before the producer saves its checkpoint.
            if (error.code == cb::kRunNotReady) continue;
            attempted.insert(spec.fork_id);
            if (error) return error.message;
        }
    }
    return {};
}
}  // namespace caliper_host
