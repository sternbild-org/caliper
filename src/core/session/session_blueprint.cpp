// session_blueprint.cpp: open-blueprint, instrument save/list/open, and panel.data command
// handlers of Session::Impl (session_internal.h).
#include "protocol/base/load_log.h"
#include <core/command_keys.gen.h>
#include "protocol/caliper_codes.gen.h"
#include "core/session/session_internal.h"
#include "core/session/instrument_files.h"
#include "core/session/piece_usage.h"
#include "core/workspace/workspace_files.h"
#include "core/blueprint/frame_diagnostics.h"
#include "compute/programs/piece.h"

#include <core/blueprint/control.h>
#include <core/source_gate.h>
#include <core/blueprint/state.h>
#include <core/session/run_control.h>

#include <algorithm>
#include <cmath>
#include <functional>

namespace caliper_builder {

namespace {

namespace fs = std::filesystem;
using nlohmann::json;
using namespace session_detail;
using namespace session_internal;

std::string normalize_sha256_hex(const std::string& sha256) {
    constexpr std::string_view kPrefix = "sha256:";
    if (sha256.size() >= kPrefix.size() && sha256.compare(0, kPrefix.size(), kPrefix) == 0)
        return sha256.substr(kPrefix.size());
    return sha256;
}

constexpr std::size_t kViewerCursorStepsMax = 4096;

json viewer_cursor_info(const ViewerInputs& in) {
    const CursorState cur = in.cursor();
    const auto kept = in.history ? in.history->kept_steps() : KeptSteps();
    json steps = json::array();
    const std::size_t start = kept.size() > kViewerCursorStepsMax ? (kept.size() - kViewerCursorStepsMax) : 0;
    for (std::size_t i = start; i < kept.size(); ++i) steps.push_back(kept[i]);
    return {{"step", cur.live ? cur.latest : cur.step},
            {"first", cur.first},
            {"latest", cur.latest},
            {"live", cur.live},
            {"playing", cur.playing},
            {"speed", cur.speed},
            {"has_history", !kept.empty()},
            {"steps", std::move(steps)}};
}

json pair_field_or_value(const json& v, const std::optional<std::string>& field) {
    if (!field) return v;
    if (!v.is_array() || v.size() != 2) return nullptr;
    if (*field == "lo") return v[0];
    if (*field == "hi") return v[1];
    return nullptr;
}

json resolve_bound_text_fields(const blueprint::Blueprint& s, const blueprint::BoundText& bt, const ViewerInputs& in,
                               RunControl* run, DataSources* sources) {
    json fields = json::object();
    std::optional<RunState> run_state;
    for (const auto& [field_name, field_spec] : bt.fields) {
        if (const auto* ref = std::get_if<blueprint::Reference>(&field_spec)) {
            json v = nullptr;
            if (ref->kind == blueprint::Reference::Kind::control) {
                const blueprint::Control* control = s.find_control(ref->target);
                const auto target = control ? blueprint::parse_control_target(control->bind) : std::nullopt;
                if (target && target->kind == blueprint::ControlTarget::Kind::param) {
                    v = ref->fallback;
                    if (run && !ref->field) {
                        if (!run_state) run_state = run->state();
                        if (run_state->attached) {
                            for (const auto& param : run_state->params) {
                                if (param.name == target->name) {
                                    v = param.pending.is_null() ? param.value : param.pending;
                                    break;
                                }
                            }
                        }
                    }
                } else {
                    v = in.values ? in.values->value(*ref) : json();
                    if (v.is_null()) v = ref->fallback;
                }
            } else if (ref->kind == blueprint::Reference::Kind::state) {
                if (ref->target == blueprint::kCursorState && in.history) {
                    const CursorState cur = in.cursor();
                    const std::string f = ref->field.value_or("step");
                    if (f == "first") v = cur.first;
                    else if (f == "latest") v = cur.latest;
                    else if (f == "step") v = cur.step;
                } else {
                    v = in.values ? in.values->value(*ref) : json();
                }
                if (v.is_null()) {
                    if (const blueprint::StateVar* sv = s.find_state(ref->target))
                        v = pair_field_or_value(blueprint::state_initial_value(*sv), ref->field);
                }
                if (v.is_null()) v = ref->fallback;
            } else {
                v = in.values ? in.values->value(*ref) : json();
                if (v.is_null()) v = ref->fallback;
            }
            fields[field_name] = std::move(v);
        } else {
            const std::string& source = std::get<std::string>(field_spec);
            // The panel generation covers columns. Read their cells only after the version check.
            if (text_column_binding(s, source)) continue;
            json v = nullptr;
            if (in.history) {
                const CursorState cursor = in.cursor();
                if (auto kept = kept_value_at(*in.history, &s, source, cursor.step, sources)) {
                    const TensorData& t = kept->second;
                    if (t.valid()) {
                        if (t.numel() == 1) {
                            const double x = t.element(0);
                            v = std::isfinite(x) ? json(x) : json(std::isnan(x) ? "NaN" : (x > 0 ? "inf" : "-inf"));
                        } else {
                            json shape = json::array();
                            for (std::int64_t d : t.shape()) shape.push_back(d);
                            v = json{{"shape", std::move(shape)}};
                        }
                    }
                }
            }
            fields[field_name] = std::move(v);
        }
    }
    return fields;
}

}  // namespace

// ---- the open blueprint ---------------------------------------------------------

CommandOutput Session::Impl::no_open_blueprint() {
    return fail(caliper_codes::kBlueprintNoOpenBlueprint,
                "No blueprint is open; blueprint.new starts one and instrument.open opens a saved one.");
}

CommandOutput Session::Impl::blueprint_new(const CommandContext& ctx) {
    std::lock_guard<std::mutex> lock(doc_mutex);
    const auto expected = ctx.invocation.expected_document;
    if (expected && *expected != (doc ? doc->id : 0))
        return fail(caliper_codes::kHistoryConflict, session_detail::kOpenInstrumentChanged);
    Document next;
    next.id = next_doc++;
    next.blueprint = new_blueprint_from_args(ctx.invocation.args);
    blueprint::ValidationReport report = blueprint::validate(checks, next.blueprint, resolver());
    if (Error e = first_blueprint_error(report.diagnostics)) {
        if (e.code == caliper_codes::kBlueprintBadId) e.code = caliper_codes::kBlueprintInvalidId;
        return CommandOutput::fail(e);
    }
    const bool staged = bool_arg(ctx.invocation.args, cmd::BlueprintNewArgs::kStaged, false);
    next.staged = staged;
    next.staged_origin = ctx.invocation.origin;
    if (!staged) {
        next.displayed_blueprint = next.blueprint;
    } else if (doc) {
        if (!doc->staged) {
            next.displayed_blueprint = doc->blueprint;
            next.displayed_instrument_id = doc->instrument_id;
            next.displayed_path = doc->path;
            next.displayed_saved_text = doc->saved_text;
        } else if (doc->displayed_blueprint) {
            next.displayed_blueprint = doc->displayed_blueprint;
            next.displayed_instrument_id = doc->displayed_instrument_id;
            next.displayed_path = doc->displayed_path;
            next.displayed_saved_text = doc->displayed_saved_text;
        }
    }
    const std::string text = blueprint::to_toml(next.blueprint);
    return CommandOutput::ok({{"text", text}}, replace_document(std::move(next)));
}

CommandOutput Session::Impl::open_loaded(LoadedBlueprint loaded, json result) {
    Document next;
    next.id = next_doc++;
    next.saved_text = blueprint::to_toml(loaded.blueprint);
    next.blueprint = std::move(loaded.blueprint);
    next.instrument_id = std::move(loaded.instrument_id);
    next.path = loaded.path;
    next.staged = false;
    next.display_working();
    result[cmd::InstrumentOpenResult::kWarnings] = warnings_json(loaded.diagnostics);
    return CommandOutput::ok(std::move(result), replace_document(std::move(next)));
}

CommandOutput Session::Impl::blueprint_open(const CommandContext& ctx) {
    std::lock_guard<std::mutex> lock(doc_mutex);
    LoadedBlueprint loaded = load_blueprint_file(str_arg(ctx.invocation.args, "path"), resolver());
    if (loaded.error) return CommandOutput::fail(loaded.error);
    json result{{"path", loaded.path}};
    return open_loaded(std::move(loaded), std::move(result));
}

CommandOutput Session::Impl::instrument_open(const CommandContext& ctx) {
    std::lock_guard<std::mutex> lock(doc_mutex);
    const auto& choice = ctx.invocation.instrument_open_choice;
    if (choice && choice->expired())
        return fail(caliper_codes::kCommandNotAllowed, "The tab switch was canceled.");
    const auto expected = ctx.invocation.expected_document;
    if (expected && *expected != (doc ? doc->id : 0))
        return fail(caliper_codes::kHistoryConflict, session_detail::kOpenInstrumentChanged);
    const std::string id = str_arg(ctx.invocation.args, "id");
    caliper_load::Span span{"instrument.open", id};
    LoadedBlueprint loaded = load_instrument(id, resolver(id));
    if (loaded.error) return CommandOutput::fail(loaded.error);
    const std::string fallback = loaded.manifest_name.empty() ? id : loaded.manifest_name;
    json result{{cmd::InstrumentOpenResult::kId, id},
                {cmd::InstrumentOpenResult::kTitle, loaded.blueprint.instrument.title.value_or(fallback)}};
    return open_loaded(std::move(loaded), std::move(result));
}

// The blueprint that the read-only commands of the browser's blueprint page read: a
// saved instrument's, read from its files without opening it, or else the
// open blueprint or the preview the invocation names.
Error Session::Impl::view_blueprint(const std::string& instrument, const std::string& preview, blueprint::Blueprint* out) {
    if (!instrument.empty()) {
        LoadedBlueprint loaded = load_instrument(instrument, {});
        if (loaded.error) return Error(loaded.error.code, loaded.error.message, "args.instrument");
        *out = evaluation_blueprint(std::move(loaded.blueprint), instrument, 0);
        return {};
    }
    std::lock_guard<std::mutex> lock(doc_mutex);
    if (!doc) return no_open_blueprint().error;
    *out = doc->blueprint;
    const Preview* p = nullptr;
    if (!preview.empty()) {
        if (Error e = use_preview(preview, "preview", &p)) return e;
        *out = p->shadow;
    }
    *out = evaluation_blueprint(std::move(*out), doc->instrument_id, doc->id);
    return {};
}

CommandOutput Session::Impl::blueprint_get(const CommandContext& ctx) {
    const std::string instrument = str_arg(ctx.invocation.args, "instrument");
    if (!instrument.empty()) {
        LoadedBlueprint loaded = load_instrument(instrument, {});
        if (loaded.error) return fail(loaded.error.code, loaded.error.message, "args.instrument");
        // Whether the app has this instrument open: only then do its live sources, the session's
        // values and the kept steps reach panel.data (the browser's viewer says so when not).
        bool shown = false;
        {
            std::lock_guard<std::mutex> lock(doc_mutex);
            shown = doc && doc->instrument_id == instrument;
        }
        json out = {{"open", true},
                    {"id", instrument},
                    {"path", loaded.path},
                    {"dirty", false},
                    {"open_in_app", shown},
                    {"text", blueprint::to_toml(loaded.blueprint)},
                    {"json", blueprint::to_json(loaded.blueprint)}};
        if (shown) {
            if (RunControl* rc = run_control.load()) {
                const json prog = rc->progress_state();
                if (prog.is_object()) out["progress"] = prog;
            }
        }
        return CommandOutput::ok(std::move(out));
    }
    std::lock_guard<std::mutex> lock(doc_mutex);
    // No blueprint open: a first look, answered as a read, not as a failure
    // (a preview needs an open blueprint, so naming one still fails).
    if (!doc && ctx.invocation.preview.empty()) return CommandOutput::ok({{"open", false}});
    if (!doc) return no_open_blueprint();
    const blueprint::Blueprint* s = &doc->blueprint;
    if (!ctx.invocation.preview.empty()) {
        const Preview* p = nullptr;
        if (Error e = use_preview(ctx.invocation.preview, "preview", &p)) return CommandOutput::fail(e);
        s = &p->shadow;
    }
    const std::string text = blueprint::to_toml(*s);
    return CommandOutput::ok({{"open", true},
                              {"id", doc->instrument_id ? json(*doc->instrument_id) : json(nullptr)},
                              {"path", doc->path ? json(*doc->path) : json(nullptr)},
                              {"dirty", doc->saved_file_changed || !doc->path || text != doc->saved_text},
                              {"text", text},
                              {"json", blueprint::to_json(*s)}});
}

CommandOutput Session::Impl::blueprint_validate(const CommandContext& ctx) {
    std::vector<blueprint::Diagnostic> diagnostics;
    // The programs of one panel share its camera: the draw host refuses the later program
    // of a conflict when it runs, and the check here tells an agent before it applies.
    auto cameras = [&](const blueprint::Blueprint& s) {
        for (blueprint::Diagnostic& d : check_panel_cameras(PieceLibrary::builtin(), workspace, s))
            diagnostics.push_back(std::move(d));
        for (blueprint::Diagnostic& d : lint_blueprint_ui(checks, PieceLibrary::builtin(), workspace, s))
            diagnostics.push_back(std::move(d));
    };
    if (ctx.invocation.args.contains("text")) {
        BlueprintTextCheck checked = check_blueprint_text(checks, str_arg(ctx.invocation.args, "text"), resolver());
        diagnostics = std::move(checked.diagnostics);
        cameras(checked.blueprint);  // an empty blueprint when the text does not parse
    } else {
        std::lock_guard<std::mutex> lock(doc_mutex);
        if (!doc) return no_open_blueprint();
        const blueprint::Blueprint* s = &doc->blueprint;
        if (!ctx.invocation.preview.empty()) {
            const Preview* p = nullptr;
            if (Error e = use_preview(ctx.invocation.preview, "preview", &p)) return CommandOutput::fail(e);
            s = &p->shadow;
        }
        diagnostics = blueprint::validate(checks, *s, resolver()).diagnostics;
        cameras(*s);
    }
    json errors = json::array();
    for (const auto& d : diagnostics)
        if (d.is_error()) errors.push_back(diagnostic_json(d));
    const bool valid = errors.empty();
    return CommandOutput::ok({{cmd::BlueprintValidateResult::kValid, valid},
                              {cmd::BlueprintValidateResult::kErrors, std::move(errors)},
                              {cmd::BlueprintValidateResult::kWarnings, warnings_json(diagnostics)}});
}

CommandOutput Session::Impl::blueprint_check(const CommandContext& ctx) {
    std::shared_ptr<SessionHost> h = current_host();
    if (!h) return fail(caliper_codes::kCommandNotBound, "blueprint.check needs the app.");

    const int width = static_cast<int>(int_arg(ctx.invocation.args, cmd::BlueprintCheckArgs::kWidth, 1440));
    const int height = static_cast<int>(int_arg(ctx.invocation.args, cmd::BlueprintCheckArgs::kHeight, 900));
    const bool reveal = bool_arg(ctx.invocation.args, cmd::BlueprintCheckArgs::kReveal, true);
    const bool has_text = ctx.invocation.args.contains(cmd::BlueprintCheckArgs::kText);

    blueprint::Blueprint s;
    bool checking_open = false;
    std::uint64_t checked_doc_id = 0;
    std::string checked_toml;
    bool schema_valid = true;
    std::vector<blueprint::Diagnostic> static_diags;
    std::vector<blueprint::Diagnostic> ui_lint_diags;

    if (has_text) {
        BlueprintTextCheck checked =
            check_blueprint_text(checks, str_arg(ctx.invocation.args, cmd::BlueprintCheckArgs::kText), resolver());
        static_diags = std::move(checked.diagnostics);
        schema_valid = !checked.error;
        if (schema_valid) s = std::move(checked.blueprint);
    } else {
        std::lock_guard<std::mutex> lock(doc_mutex);
        if (!doc) return no_open_blueprint();
        if (!ctx.invocation.preview.empty()) {
            const Preview* p = nullptr;
            if (Error e = use_preview(ctx.invocation.preview, "preview", &p)) return CommandOutput::fail(e);
            s = p->shadow;
        } else {
            s = doc->blueprint;
            checking_open = true;
            checked_doc_id = doc->id;
            checked_toml = blueprint::to_toml(s);
        }
        s = evaluation_blueprint(std::move(s), doc->instrument_id, doc->id);
        static_diags = blueprint::validate(checks, s, resolver()).diagnostics;
        for (const auto& d : static_diags) {
            if (d.is_error()) schema_valid = false;
        }
    }

    if (schema_valid) {
        for (blueprint::Diagnostic& d : check_panel_cameras(PieceLibrary::builtin(), workspace, s)) {
            if (d.is_error()) schema_valid = false;
            static_diags.push_back(std::move(d));
        }
        ui_lint_diags = lint_blueprint_ui(checks, PieceLibrary::builtin(), workspace, s);
    }

    auto is_correctness_ui_lint = [](std::string_view code) -> bool {
        return code == caliper_codes::kPieceUiLintEmptyPanel || code == caliper_codes::kPieceUiLintBakedData ||
               code == caliper_codes::kPieceUiLintUnreadableText;
    };
    auto make_lint_item = [](const blueprint::Diagnostic& d, const char* severity) -> json {
        const Error e = d.to_error();
        return json{{cmd::BlueprintCheckResult::kSeverity, severity},
                    {cmd::BlueprintCheckResult::kCode, e.code},
                    {cmd::BlueprintCheckResult::kMessage, e.message},
                    {cmd::BlueprintCheckResult::kWhere, e.where},
                    {cmd::BlueprintCheckResult::kLine, d.line},
                    {cmd::BlueprintCheckResult::kColumn, d.column}};
    };

    json lint = json::array();
    for (const auto& d : static_diags) {
        if (d.is_error()) lint.push_back(make_lint_item(d, "error"));
    }
    for (const auto& d : ui_lint_diags) {
        lint.push_back(make_lint_item(d, is_correctness_ui_lint(d.code) ? "error" : "warning"));
    }

    auto current_staged = [&]() -> bool {
        std::lock_guard<std::mutex> lock(doc_mutex);
        return doc && doc->staged;
    };

    if (!schema_valid || s.panels.empty()) {
        return CommandOutput::ok({
            {cmd::BlueprintCheckResult::kOk, false},
            {cmd::BlueprintCheckResult::kStaged, current_staged()},
            {cmd::BlueprintCheckResult::kRevealed, false},
            {cmd::BlueprintCheckResult::kTotalFrameMs, 0.0},
            {cmd::BlueprintCheckResult::kPeakHeapBytes, std::uint64_t(0)},
            {cmd::BlueprintCheckResult::kHeapGrowthBytes, std::int64_t(0)},
            {cmd::BlueprintCheckResult::kGuardUsage, json::object()},
            {cmd::BlueprintCheckResult::kPanels, json::array()},
            {cmd::BlueprintCheckResult::kReplay, json::array()},
            {cmd::BlueprintCheckResult::kRuntimeErrors, json::array()},
            {cmd::BlueprintCheckResult::kMissingSources, json::array()},
            {cmd::BlueprintCheckResult::kEmptySources, json::array()},
            {cmd::BlueprintCheckResult::kNanValues, json::array()},
            {cmd::BlueprintCheckResult::kClippedText, json::array()},
            {cmd::BlueprintCheckResult::kOverlappingText, json::array()},
            {cmd::BlueprintCheckResult::kLint, std::move(lint)},
        });
    }

    BlueprintCheckOptions check_opts;
    check_opts.check_bad_data = bool_arg(ctx.invocation.args, cmd::BlueprintCheckArgs::kCheckBadData, false);
    if (const auto sizes = ctx.invocation.args.find(cmd::BlueprintCheckArgs::kSizes);
        sizes != ctx.invocation.args.end()) {
        if (!sizes->is_array() || sizes->size() < cmd::BlueprintCheckArgs::kSizesMinItems ||
            sizes->size() > cmd::BlueprintCheckArgs::kSizesMaxItems)
            return fail(caliper_codes::kCommandInvalidArgs, "sizes must contain one to four window sizes.", "args.sizes");
        for (const auto& size : *sizes) {
            if (!size.is_array() || size.size() != 2 || !size[0].is_number_integer() || !size[1].is_number_integer() ||
                size[0] < 320 || size[0] > 4096 || size[1] < 240 || size[1] > 4096)
                return fail(caliper_codes::kCommandInvalidArgs,
                            "Each size must be [width, height] within [320, 240] and [4096, 4096].", "args.sizes");
            check_opts.sizes.emplace_back(size[0].get<int>(), size[1].get<int>());
        }
    } else if (bool_arg(ctx.invocation.args, cmd::BlueprintCheckArgs::kCheckSizes, false)) {
        check_opts.sizes = {{960, 600}, {1440, 900}};
    }
    if (ctx.invocation.args.contains(cmd::BlueprintCheckArgs::kGestures) &&
        ctx.invocation.args[cmd::BlueprintCheckArgs::kGestures].is_array()) {
        const json& arr = ctx.invocation.args[cmd::BlueprintCheckArgs::kGestures];
        if (arr.size() > kBlueprintCheckGesturesMax) {
            return fail(caliper_codes::kCommandInvalidArgs,
                        "gestures may hold at most " + std::to_string(kBlueprintCheckGesturesMax) + " steps.",
                        "args.gestures");
        }
        check_opts.gestures.reserve(arr.size());
        for (std::size_t idx = 0; idx < arr.size(); ++idx) {
            const json& item = arr[idx];
            if (!item.is_object()) {
                return fail(caliper_codes::kCommandInvalidArgs, "Each gesture step must be an object.",
                            "args.gestures[" + std::to_string(idx) + "]");
            }
            BlueprintGestureStep gs;
            gs.op = str_arg(item, cmd::BlueprintCheckGesture::kOp);
            if (gs.op != cmd::BlueprintCheckGesture::kOpMove && gs.op != cmd::BlueprintCheckGesture::kOpDown &&
                gs.op != cmd::BlueprintCheckGesture::kOpUp && gs.op != cmd::BlueprintCheckGesture::kOpClick &&
                gs.op != cmd::BlueprintCheckGesture::kOpDrag && gs.op != cmd::BlueprintCheckGesture::kOpWheel &&
                gs.op != cmd::BlueprintCheckGesture::kOpKey && gs.op != cmd::BlueprintCheckGesture::kOpWait &&
                gs.op != cmd::BlueprintCheckGesture::kOpSettle) {
                return fail(caliper_codes::kCommandInvalidArgs,
                            "Unsupported gesture op '" + gs.op + "'.",
                            "args.gestures[" + std::to_string(idx) + "].op");
            }
            auto read_opt_num = [&](const char* key) -> std::optional<double> {
                const auto it = item.find(key);
                if (it == item.end() || !it->is_number()) return std::nullopt;
                const double v = it->get<double>();
                return std::isfinite(v) ? std::optional<double>(v) : std::nullopt;
            };
            gs.x = read_opt_num("x");
            gs.y = read_opt_num("y");
            gs.x2 = read_opt_num("x2");
            gs.y2 = read_opt_num("y2");
            gs.panel = str_arg(item, "panel");
            if (!gs.panel.empty() && !s.find_panel(gs.panel) && !s.find_control(gs.panel)) {
                return fail(caliper_codes::kCommandInvalidArgs,
                            "Unknown gesture panel or control '" + gs.panel + "'.",
                            "args.gestures[" + std::to_string(idx) + "].panel");
            }
            gs.fx = read_opt_num("fx");
            gs.fy = read_opt_num("fy");
            gs.fx2 = read_opt_num("fx2");
            gs.fy2 = read_opt_num("fy2");
            gs.button = static_cast<int>(std::clamp<std::int64_t>(int_arg(item, cmd::BlueprintCheckGesture::kButton, 0),
                                                                  cmd::BlueprintCheckGesture::kButtonMinimum,
                                                                  cmd::BlueprintCheckGesture::kButtonMaximum));
            gs.wheel_x = read_opt_num("wheel_x").value_or(0.0);
            gs.wheel_y = read_opt_num("wheel_y").value_or(0.0);
            gs.key = str_arg(item, "key");
            if (item.contains("frames") && item["frames"].is_number_integer()) {
                const int max_frames = (gs.op == "settle")
                                           ? kBlueprintCheckGestureSettleFramesMax
                                           : kBlueprintCheckGestureDragFramesMax;
                gs.frames = static_cast<int>(
                    std::clamp<std::int64_t>(item["frames"].get<std::int64_t>(), 1, max_frames));
            }
            gs.dt = std::clamp(read_opt_num(cmd::BlueprintCheckGesture::kDt).value_or(1.0 / 60.0),
                               cmd::BlueprintCheckGesture::kDtMinimum, cmd::BlueprintCheckGesture::kDtMaximum);
            gs.expect_linked_change = bool_arg(item, "expect_linked_change", false);
            check_opts.gestures.push_back(std::move(gs));
        }
    }

    const ShownValues values(*working, s);
    const ChainContext chain = chain_context(working->open_history(), values);
    std::vector<PanelData> resolved_panels;
    resolved_panels.reserve(s.panels.size());
    blueprint::Blueprint s_draw = s;
    for (blueprint::Panel& p : s_draw.panels) {
        resolved_panels.push_back(resolve_panel(s, p.id, *store, options.resolve, &sources, &chain));
        p = panel_with_values(p, &chain);
    }

    if (!check_opts.gestures.empty()) {
        check_opts.raw_blueprint = &s;
        std::shared_ptr<StepHistory> hist_clone = history.clone(working->open_history().key());
        std::shared_ptr<ValueStore> val_clone = checking_open ? working->values.clone() : std::make_unique<ValueStore>();
        if (!checking_open) {
            hist_clone->configure(s);
            val_clone->reset(s);
            val_clone->set_cursor(hist_clone->cursor());
        }
        check_opts.replay_history = std::move(hist_clone);
        check_opts.replay_values = std::move(val_clone);
        check_opts.resolve_panel = [this](const blueprint::Blueprint& bp, std::string_view panel_id,
                                          const ChainContext& replay_chain) -> PanelData {
            return caliper_builder::resolve_panel(bp, panel_id, *store, options.resolve, &sources, &replay_chain);
        };
        check_opts.panel_generation = [this](const blueprint::Blueprint& bp, std::string_view panel_id,
                                             const ChainContext& replay_chain) -> std::uint64_t {
            return caliper_builder::panel_generation(bp, panel_id, sources, &replay_chain);
        };
    }

    CommandOutput host_out = h->check_blueprint(s_draw, resolved_panels, width, height, check_opts);
    if (host_out.read) {
        auto& resume = host_out.read->resume;
        resume = [this, next = std::move(resume), s = std::move(s), lint = std::move(lint), schema_valid,
                  checking_open, reveal, checked_doc_id, checked_toml = std::move(checked_toml),
                  origin = ctx.invocation.origin]() mutable -> std::optional<CommandOutput> {
            auto result = next();
            if (!result) return std::nullopt;
            return finish_blueprint_check(std::move(*result), s, std::move(lint), schema_valid, checking_open,
                                          reveal, checked_doc_id, checked_toml, origin);
        };
        return host_out;
    }
    return finish_blueprint_check(std::move(host_out), s, std::move(lint), schema_valid, checking_open,
                                  reveal, checked_doc_id, checked_toml, ctx.invocation.origin);
}

CommandOutput Session::Impl::finish_blueprint_check(CommandOutput host_out, const blueprint::Blueprint& s,
                                                     json lint, bool schema_valid, bool checking_open, bool reveal,
                                                     std::uint64_t checked_doc_id, const std::string& checked_toml,
                                                     CommandOrigin origin) {
    if (host_out.error) return host_out;

    const json& hr = host_out.result;
    json panels = hr.contains(cmd::BlueprintCheckResult::kPanels) && hr[cmd::BlueprintCheckResult::kPanels].is_array()
                      ? hr[cmd::BlueprintCheckResult::kPanels]
                      : json::array();
    json replay = hr.contains(cmd::BlueprintCheckResult::kReplay) && hr[cmd::BlueprintCheckResult::kReplay].is_array()
                      ? hr[cmd::BlueprintCheckResult::kReplay]
                      : json::array();
    json runtime_errors = hr.contains(cmd::BlueprintCheckResult::kRuntimeErrors) &&
                                  hr[cmd::BlueprintCheckResult::kRuntimeErrors].is_array()
                              ? hr[cmd::BlueprintCheckResult::kRuntimeErrors]
                              : json::array();
    json missing_sources = hr.contains(cmd::BlueprintCheckResult::kMissingSources) &&
                                   hr[cmd::BlueprintCheckResult::kMissingSources].is_array()
                               ? hr[cmd::BlueprintCheckResult::kMissingSources]
                               : json::array();
    json empty_sources =
        hr.contains(cmd::BlueprintCheckResult::kEmptySources) && hr[cmd::BlueprintCheckResult::kEmptySources].is_array()
            ? hr[cmd::BlueprintCheckResult::kEmptySources]
            : json::array();
    json nan_values =
        hr.contains(cmd::BlueprintCheckResult::kNanValues) && hr[cmd::BlueprintCheckResult::kNanValues].is_array()
            ? hr[cmd::BlueprintCheckResult::kNanValues]
            : json::array();
    json clipped_text =
        hr.contains(cmd::BlueprintCheckResult::kClippedText) && hr[cmd::BlueprintCheckResult::kClippedText].is_array()
            ? hr[cmd::BlueprintCheckResult::kClippedText]
            : json::array();
    json overlapping_text = hr.contains(cmd::BlueprintCheckResult::kOverlappingText) &&
                                    hr[cmd::BlueprintCheckResult::kOverlappingText].is_array()
                                ? hr[cmd::BlueprintCheckResult::kOverlappingText]
                                : json::array();
    const double total_frame_ms = hr.contains(cmd::BlueprintCheckResult::kTotalFrameMs) &&
                                          hr[cmd::BlueprintCheckResult::kTotalFrameMs].is_number()
                                      ? hr[cmd::BlueprintCheckResult::kTotalFrameMs].get<double>()
                                      : 0.0;
    const std::uint64_t peak_heap_bytes =
        hr.contains(cmd::BlueprintCheckResult::kPeakHeapBytes) &&
                hr[cmd::BlueprintCheckResult::kPeakHeapBytes].is_number_unsigned()
            ? hr[cmd::BlueprintCheckResult::kPeakHeapBytes].get<std::uint64_t>()
            : (hr.contains(cmd::BlueprintCheckResult::kPeakHeapBytes) &&
                       hr[cmd::BlueprintCheckResult::kPeakHeapBytes].is_number_integer()
                   ? static_cast<std::uint64_t>(
                         std::max<std::int64_t>(0, hr[cmd::BlueprintCheckResult::kPeakHeapBytes].get<std::int64_t>()))
                   : std::uint64_t(0));
    const std::int64_t heap_growth_bytes = hr.contains(cmd::BlueprintCheckResult::kHeapGrowthBytes) &&
                                                   hr[cmd::BlueprintCheckResult::kHeapGrowthBytes].is_number_integer()
                                               ? hr[cmd::BlueprintCheckResult::kHeapGrowthBytes].get<std::int64_t>()
                                               : std::int64_t(0);
    json guard_usage =
        hr.contains(cmd::BlueprintCheckResult::kGuardUsage) && hr[cmd::BlueprintCheckResult::kGuardUsage].is_object()
            ? hr[cmd::BlueprintCheckResult::kGuardUsage]
            : json::object();
    for (auto& p : panels) {
        if (!p.is_object()) continue;
        if (!p.contains(cmd::BlueprintCheckResult::kPeakHeapBytes))
            p[cmd::BlueprintCheckResult::kPeakHeapBytes] = std::uint64_t(0);
        if (!p.contains(cmd::BlueprintCheckResult::kHeapGrowthBytes))
            p[cmd::BlueprintCheckResult::kHeapGrowthBytes] = std::int64_t(0);
        if (!p.contains(cmd::BlueprintCheckResult::kGuardUsage))
            p[cmd::BlueprintCheckResult::kGuardUsage] = json::object();
    }
    if (hr.contains(cmd::BlueprintCheckResult::kLint) && hr[cmd::BlueprintCheckResult::kLint].is_array()) {
        for (const auto& item : hr[cmd::BlueprintCheckResult::kLint]) {
            if (!item.is_object()) continue;
            const std::string sev = item.value(cmd::BlueprintCheckResult::kSeverity, std::string("error"));
            lint.push_back({
                {cmd::BlueprintCheckResult::kSeverity, sev == "warning" ? "warning" : "error"},
                {cmd::BlueprintCheckResult::kCode, item.value(cmd::BlueprintCheckResult::kCode, std::string())},
                {cmd::BlueprintCheckResult::kMessage, item.value(cmd::BlueprintCheckResult::kMessage, std::string())},
                {cmd::BlueprintCheckResult::kWhere, item.value(cmd::BlueprintCheckResult::kWhere, std::string())},
                {cmd::BlueprintCheckResult::kLine, item.value(cmd::BlueprintCheckResult::kLine, 0)},
                {cmd::BlueprintCheckResult::kColumn, item.value(cmd::BlueprintCheckResult::kColumn, 0)},
            });
        }
    }

    // Add a quality warning when the host reports timing without a slow-frame finding.
    constexpr double frame_cap = blueprint::piece_limits::kFrameMsMax;
    std::map<std::string, double> panel_frame_caps;
    for (const blueprint::Program& prog : s.programs) {
        if (!prog.piece || !prog.panel) continue;
        const FoundPiece fp = resolve_pin(PieceLibrary::builtin(), workspace, s, *prog.piece);
        if (!fp.error && fp.piece.ui && fp.piece.ui->frame_ms) {
            // A piece can request a tighter budget but cannot extend the display interval.
            panel_frame_caps[*prog.panel] = std::min(frame_cap, *fp.piece.ui->frame_ms);
        }
    }
    bool panels_ready = true;
    for (const auto& p : panels) {
        if (!p.is_object()) continue;
        const bool panel_incomplete = p.value("loading", false) || p.value("partial_frame", false);
        if (panel_incomplete) panels_ready = false;
        const std::string pid = p.value("id", std::string());
        const double fms = p.value("frame_ms", 0.0);
        const std::string panel_runtime_error = p.value("runtime_error", std::string());
        const auto cap_it = panel_frame_caps.find(pid);
        const double cap = cap_it != panel_frame_caps.end() ? cap_it->second : frame_cap;
        if (!panel_incomplete && panel_runtime_error.empty() && fms > cap) {
            const std::string where = "panel." + pid;
            bool already_linted = false;
            for (const auto& item : lint) {
                if (item.is_object() &&
                    item.value(cmd::BlueprintCheckResult::kCode, std::string()) ==
                        caliper_codes::kPieceUiLintSlowFrame &&
                    item.value(cmd::BlueprintCheckResult::kWhere, std::string()) == where) {
                    already_linted = true;
                    break;
                }
            }
            if (!already_linted) {
                lint.push_back({
                    {cmd::BlueprintCheckResult::kSeverity, "warning"},
                    {cmd::BlueprintCheckResult::kCode, caliper_codes::kPieceUiLintSlowFrame},
                    {cmd::BlueprintCheckResult::kMessage,
                     blueprint::slow_frame_warning("Panel", pid, "host-reported", fms, cap)},
                    {cmd::BlueprintCheckResult::kWhere, where},
                    {cmd::BlueprintCheckResult::kLine, 0},
                    {cmd::BlueprintCheckResult::kColumn, 0},
                });
            }
        }
    }

    bool replay_links_ok = true;
    for (const auto& step : replay) {
        if (step.is_object() && !step.value("linked_changed", true)) {
            replay_links_ok = false;
        }
    }

    auto has_non_eval = [](const json& arr) -> bool {
        for (const auto& entry : arr) {
            if (!entry.is_string()) return true;
            if (!caliper::mentions_on_demand_catalog(entry.get_ref<const std::string&>())) return true;
        }
        return false;
    };

    auto has_lint_error = [](const json& arr) -> bool {
        for (const auto& item : arr) {
            if (!item.is_object() ||
                item.value(cmd::BlueprintCheckResult::kSeverity, std::string("error")) != "warning")
                return true;
        }
        return false;
    };

    const bool ok = schema_valid && !panels.empty() && panels_ready && runtime_errors.empty() && nan_values.empty() &&
                    clipped_text.empty() && overlapping_text.empty() && !has_non_eval(missing_sources) &&
                    !has_non_eval(empty_sources) && replay_links_ok && !has_lint_error(lint);

    bool revealed = false;
    bool now_staged = false;
    CommandOrigin reveal_origin = origin;
    {
        std::lock_guard<std::mutex> lock(doc_mutex);
        if (checking_open && ok && reveal && doc && doc->id == checked_doc_id && doc->staged &&
            blueprint::to_toml(doc->blueprint) == checked_toml) {
            edit_document();
            doc->staged = false;
            doc->staged_orbits.clear();
            doc->displayed_blueprint = doc->blueprint;
            doc->displayed_instrument_id = doc->instrument_id;
            doc->displayed_path = doc->path;
            doc->displayed_saved_text = doc->saved_text;
            revealed = true;
            state_changed();
            if (doc->staged_origin == CommandOrigin::agent || doc->staged_origin == CommandOrigin::mcp) {
                reveal_origin = doc->staged_origin;
            }
        }
        now_staged = doc && doc->staged;
    }
    // A check has no journal entry, thus nothing else selects the state of the window for the blueprint it shows now.
    if (revealed) reset_instruments();
    if (revealed && options.on_blueprint_revealed) {
        options.on_blueprint_revealed(reveal_origin);
    }

    json result = {
        {cmd::BlueprintCheckResult::kOk, ok},
        {cmd::BlueprintCheckResult::kStaged, now_staged},
        {cmd::BlueprintCheckResult::kRevealed, revealed},
        {cmd::BlueprintCheckResult::kTotalFrameMs, total_frame_ms},
        {cmd::BlueprintCheckResult::kPeakHeapBytes, peak_heap_bytes},
        {cmd::BlueprintCheckResult::kHeapGrowthBytes, heap_growth_bytes},
        {cmd::BlueprintCheckResult::kGuardUsage, std::move(guard_usage)},
        {cmd::BlueprintCheckResult::kPanels, std::move(panels)},
        {cmd::BlueprintCheckResult::kReplay, std::move(replay)},
        {cmd::BlueprintCheckResult::kChecks, hr.value(cmd::BlueprintCheckResult::kChecks, json::array())},
        {cmd::BlueprintCheckResult::kRuntimeErrors, std::move(runtime_errors)},
        {cmd::BlueprintCheckResult::kMissingSources, std::move(missing_sources)},
        {cmd::BlueprintCheckResult::kEmptySources, std::move(empty_sources)},
        {cmd::BlueprintCheckResult::kNanValues, std::move(nan_values)},
        {cmd::BlueprintCheckResult::kClippedText, std::move(clipped_text)},
        {cmd::BlueprintCheckResult::kOverlappingText, std::move(overlapping_text)},
        {cmd::BlueprintCheckResult::kLint, std::move(lint)},
    };
    // SessionHost supplies the draw context. A single draw leaves checks empty.
    for (const auto key : {cmd::BlueprintCheckResult::kCanEvaluate, cmd::BlueprintCheckResult::kWidth,
                           cmd::BlueprintCheckResult::kHeight, cmd::BlueprintCheckResult::kFixture}) {
        if (const auto field = hr.find(key); field != hr.end()) result[key] = *field;
    }
    return CommandOutput::ok(std::move(result));
}

// The live catalog has the IDs of the script. Another session can give a program another ID there, thus a
// second ID must not go into a blueprint. An own one becomes the ID of the blueprint. The one of another
// instrument is refused, because its program ends with that instrument.
Error Session::Impl::use_own_program_ids(json& args) const {
    blueprint::Blueprint open;
    std::map<std::string, std::string> others;   // by ID in the script: the instrument
    {
        std::lock_guard<std::mutex> lock(script_programs_mutex);
        for (const auto& [instrument, programs] : script_programs)
            if (instrument == open_state_key) open.script_ids = programs.ids;
            else for (const auto& [id, name] : programs.ids) others.emplace(name, instrument);
    }
    if (open.script_ids.empty() && others.empty()) return {};
    Error error;
    const std::function<void(json&)> visit = [&](json& value) {
        if (value.is_structured())
            for (json& item : value) visit(item);
        if (!value.is_string()) return;
        const std::string text = open.with_own_ids(value.get<std::string>());
        for (const auto& [name, instrument] : others)
            if (!error && text.find(name) != std::string::npos)
                error = Error(caliper_codes::kProgramNotFound,
                              "The program " + name + " of the script belongs to the instrument " + instrument +
                                  ". Add the program to this blueprint, and use its ID here.", "args");
        value = text;
    };
    visit(args);
    return error;
}

// apply_blueprint_edit(), and for program.create and program.patch of an
// instance of a piece the resolution of its pin against the library, the
// workspace and the blueprint's inline pieces (piece_commands.h): the missing
// or changed piece refuses the edit, a pin without a hash takes the
// piece's, and `args` gets that hash so that the journal replays it. `args` also
// gets the program IDs of the blueprint in place of the IDs in the script.
BlueprintEdit Session::Impl::edit_blueprint(const blueprint::Blueprint& s, const std::string& name, json& args) {
    if (Error e = use_own_program_ids(args)) {
        BlueprintEdit refused;
        refused.error = std::move(e);
        return refused;
    }
    const blueprint::SourceResolver res = resolver();
    BlueprintEdit e = apply_blueprint_edit(checks, s, name, args, res);
    if (e.error || (name != "program.create" && name != "program.patch")) return e;
    const std::string id = str_arg(args, "id");
    if (Error err = complete_instance(PieceLibrary::builtin(), workspace, e.blueprint, id, res, &args)) {
        BlueprintEdit refused;
        refused.error = std::move(err);
        return refused;
    }
    return e;
}

// A dry run, whether it succeeds or fails, and an edit that leaves the
// blueprint as it was report no effect, so the registry treats them as reads:
// the redo stack stays, no undo step is filed and the journal is not
// written.
CommandOutput Session::Impl::blueprint_edit(const CommandContext& ctx) {
    // camera.save saves the app's current orbit (interactive_commands.h):
    // the session asks the app for it before the edit, without the lock.
    json camera_args;
    if (ctx.invocation.name == "camera.save" && !ctx.invocation.args.contains("orbit")) {
        std::shared_ptr<SessionHost> h = current_host();
        if (!h) return fail(caliper_codes::kCommandNotBound, "camera.save needs the app.");
        CommandOutput got = h->camera_command("camera.get", {{"panel", str_arg(ctx.invocation.args, "panel")}});
        if (got.error) return got;
        camera_args = ctx.invocation.args;
        camera_args["orbit"] = got.result.value("orbit", json());
    }
    std::lock_guard<std::mutex> lock(doc_mutex);
    json args = camera_args.is_null() ? ctx.invocation.args : camera_args;
    const bool dry = bool_arg(args, cmd::BlueprintSetTextArgs::kDryRun, false);
    if (!ctx.invocation.preview.empty()) return preview_edit(ctx, dry);
    auto refused = [dry](CommandOutput out) {
        out.no_effect = dry;
        return out;
    };
    if (!doc) return refused(no_open_blueprint());
    // An edit the person reviewed runs only as it was shown.
    const std::optional<Reviewed> shown = dry ? std::nullopt : take_reviewed(ctx.invocation);
    BlueprintEdit e = edit_blueprint(doc->blueprint, ctx.invocation.name, args);
    if (shown)
        if (Error changed = reviewed_conflict(*shown, e.error, e.blueprint)) return CommandOutput::fail(changed);
    if (e.error) return refused(CommandOutput::fail(e.error));
    const std::string before_text = blueprint::to_toml(doc->blueprint);
    const std::string after_text = blueprint::to_toml(e.blueprint);
    const std::string label = blueprint_label();
    json result = std::move(e.result);
    result[cmd::BlueprintEditResult::kWarnings] = warnings_json(e.warnings);
    result[cmd::BlueprintEditResult::kDiff] = unified_line_diff(before_text, after_text, "a/" + label, "b/" + label);
    result[cmd::BlueprintEditResult::kApplied] = !dry;
    if (dry || e.blueprint == doc->blueprint) return CommandOutput::unchanged(std::move(result));
    const std::size_t bytes = 2 * (before_text.size() + after_text.size()) + 512;
    std::optional<bool> set_staged;
    if (ctx.invocation.name == "blueprint.set_text" && bool_arg(args, cmd::BlueprintSetTextArgs::kStaged, false)) {
        set_staged = true;
    }
    CommandOutput out = CommandOutput::ok(
        std::move(result),
        change_blueprint(std::move(e.blueprint), !ctx.invocation.merge_key.empty(), bytes, set_staged,
                         ctx.invocation.origin));
    // camera.save journals the orbit it saved, so that a replay of the
    // journal and a redo need no app; a program edit journals the hash
    // of the piece it pinned.
    out.recorded_args = camera_args;
    if (args != ctx.invocation.args) out.recorded_args = args;
    return out;
}

CommandOutput Session::Impl::provenance_approve(const CommandContext& ctx) {
    if (ctx.invocation.origin != CommandOrigin::ui)
        return fail(caliper_codes::kCommandNotAllowed, "Only the person in Caliper App may approve a foreign piece.");
    const std::string target = str_arg(ctx.invocation.args, "target");
    const std::string sha256 = str_arg(ctx.invocation.args, "sha256");
    std::lock_guard<std::mutex> lock(doc_mutex);
    if (!doc) return no_open_blueprint();
    if (!doc->blueprint.provenance.foreign)
        return CommandOutput::unchanged({{"approved", true}, {"target", target}, {"sha256", sha256}});
    const bool found_program =
        std::any_of(doc->blueprint.programs.begin(), doc->blueprint.programs.end(),
                    [&](const blueprint::Program& p) { return blueprint::program_target(p) == target; });
    if (!found_program)
        return fail(caliper_codes::kProgramNotFound, "The open blueprint has no program for " + target + ".",
                    "args.target");
    blueprint::Blueprint after = doc->blueprint;
    for (const blueprint::ReviewedSource& rp : after.provenance.reviewed)
        if (rp.target == target && rp.sha256 == sha256)
            return CommandOutput::unchanged({{"approved", true}, {"target", target}, {"sha256", sha256}});
    bool updated = false;
    for (blueprint::ReviewedSource& rp : after.provenance.reviewed) {
        if (rp.target == target) {
            rp.sha256 = sha256;
            updated = true;
            break;
        }
    }
    if (!updated) {
        if (after.provenance.reviewed.size() >= blueprint::program_limits::kPrograms)
            return fail(caliper_codes::kBlueprintTooMany,
                        "provenance.reviewed lists " + std::to_string(after.provenance.reviewed.size()) +
                            " sources; the limit is " + std::to_string(blueprint::program_limits::kPrograms) + ".",
                        "provenance.reviewed");
        after.provenance.reviewed.push_back(blueprint::ReviewedSource{target, sha256});
    }
    const blueprint::ValidationReport report = blueprint::validate(checks, after, resolver());
    if (Error e = first_blueprint_error(report.diagnostics)) return CommandOutput::fail(e);
    const std::size_t bytes = 2 * blueprint::to_toml(after).size() + 256;
    return CommandOutput::ok({{"approved", true}, {"target", target}, {"sha256", sha256}},
                             change_blueprint(std::move(after), false, bytes));
}

Error Session::approve_foreign_piece(const std::string& target, const std::string& sha256) {
    CommandInvocation inv;
    inv.name = "provenance.approve";
    inv.args = {{"target", target}, {"sha256", normalize_sha256_hex(sha256)}};
    inv.origin = CommandOrigin::ui;
    const CommandResult r = invoke(std::move(inv));
    return r.ok ? Error{} : r.error;
}

std::future<CommandResult> Session::submit_approve_foreign_piece(const std::string& target, const std::string& sha256) {
    CommandInvocation inv;
    inv.name = "provenance.approve";
    inv.args = {{"target", target}, {"sha256", normalize_sha256_hex(sha256)}};
    inv.origin = CommandOrigin::ui;
    return impl_->queue->submit(std::move(inv));
}

// ---- instruments and panel data --------------------------------------------

CommandOutput Session::Impl::instrument_save(const CommandContext& ctx) {
    std::lock_guard<std::mutex> lock(doc_mutex);
    if (!doc) return no_open_blueprint();
    const json& a = ctx.invocation.args;
    const auto& title = ctx.invocation.instrument_save_title;
    if (!title.empty() &&
        (ctx.invocation.origin != CommandOrigin::ui || !a.contains(cmd::InstrumentSaveArgs::kId) || doc->instrument_id))
        return fail(caliper_codes::kCommandInvalidArgs, "The save dialog can name only a new instrument with an id.");
    if (a.contains(cmd::InstrumentSaveArgs::kDocumentId) &&
        a.at(cmd::InstrumentSaveArgs::kDocumentId).get<std::uint64_t>() != doc->id)
        return fail(caliper_codes::kHistoryConflict, session_detail::kOpenInstrumentChanged);
    const std::string requested = str_arg(a, cmd::InstrumentSaveArgs::kId);
    // Only an explicit overwrite can replace an existing instrument.
    const bool overwrite = bool_arg(a, cmd::InstrumentSaveArgs::kOverwrite, false);
    if (a.contains(cmd::InstrumentSaveArgs::kId) && !valid_id(requested))
        return fail(caliper_codes::kBlueprintInvalidId, "An instrument id matches [a-z][a-z0-9_-]{0,63}.", "args.id");

    auto gather = [](const DrainToken&, Impl& owner, const CommandContext& request,
                     std::uint64_t document, bool overwrite) {
        const auto& inv = request.invocation;
        std::lock_guard<std::mutex> lock(owner.doc_mutex);
        // Follow a rename of this document, but never save a replacement document.
        auto draft = owner.doc && owner.doc->id == document ? std::make_shared<const Document>(*owner.doc) : nullptr;
        auto saved = draft ? draft->blueprint : blueprint::Blueprint{};
        if (!inv.instrument_save_title.empty()) saved.instrument.title = inv.instrument_save_title;
        // Live sources belong to the drain. The worker receives their validation result.
        auto diagnostic = draft ? first_blueprint_error(blueprint::validate(owner.checks, saved, owner.resolver()).diagnostics) : Error{};
        auto digest = request.approved_digest ? std::make_optional(*request.approved_digest) : std::nullopt;
        return std::make_tuple(
            std::move(draft), owner.ws(), inv.args, inv.origin, str_arg(inv.args, cmd::InstrumentSaveArgs::kId),
            owner.options.scope_instrument_evaluations, overwrite, inv.instrument_save_copy, digest, diagnostic, std::move(saved));
    };
    return jobs->prepare(*ctx.drain, ctx, gather, [](auto values, JobControl& control) -> CommandJobs::Reply {
        auto [draft, root, a, origin, requested, scope, overwrite, copy, digest, diagnostic, saved_blueprint] = std::move(values);
        if (!draft) return fail(caliper_codes::kHistoryConflict, session_detail::kOpenInstrumentChanged);
        std::error_code lock_error;
        caliper_workspace::WorkspaceLock workspace_lock(root, lock_error, {}, true, &control);
        if (lock_error) return fail(caliper_codes::kSessionIo, "The workspace is unavailable: " + lock_error.message());
        // Choose a free name after earlier saves and under the same lock as publication.
        const auto id = requested.empty() ? default_save_id(root, *draft) : requested;
        if (Error e = check_instrument_folder(root, id)) return CommandOutput::fail(e);
        if (Error e = writable_instrument(root, id)) return CommandOutput::fail(e);
        if (diagnostic) return CommandOutput::fail(diagnostic);
        const fs::path folder = root / "instruments" / fs::u8path(id);
        const fs::path manifest = folder / fs::u8path(id + ".caliper.toml");
        const fs::path blueprint_file = folder / fs::u8path(id + ".blueprint.toml");
        SaveTarget target;
        if (Error e = read_save_target(root, id, target)) return CommandOutput::fail(e);
        const bool exists = target.manifest || target.blueprint;
        if (exists && !overwrite)
            return fail(caliper_codes::kInstrumentExists,
                        "An instrument " + id + " is saved already; set overwrite to replace it.", "args.id");
        const std::string text = blueprint::to_toml(saved_blueprint);
        if (!user_origin(origin) && (exists || digest) &&
            (!digest || *digest != target.digest(id, draft->id, text)))
            return fail(caliper_codes::kHistoryConflict, "The save target or draft differs from the approved files.");
        // The manifest id is the one the caller names (the schema holds it to the
        // manifest's grammar). Without one, an overwrite keeps the saved manifest's
        // id and version, and a new instrument is local.<id>.
        const bool named = a.contains(cmd::InstrumentSaveArgs::kManifestId);
        std::string manifest_id = str_arg(a, cmd::InstrumentSaveArgs::kManifestId);
        // A new local manifest starts at its initial version. Preserve an existing version.
        std::string version = "0.1.0";
        // An overwrite keeps the target guide. A new instrument has no guide.
        std::string guide;
        if (target.manifest) {
            ManifestInfo old = manifest_info(*target.manifest, manifest.u8string());
            if (!old.error && !old.version.empty()) version = old.version;
            if (!named && !old.error) manifest_id = old.id;
            guide = std::move(old.guide);
        } else if (copy && draft->instrument_id) {
            // The edited blueprint has no guide. Read the original under the same workspace lock.
            // A manifest that cannot be read gives no guide, and the copy still keeps the edits.
            const auto& source = *draft->instrument_id;
            guide = read_manifest(root, root / "instruments" / source / (source + ".caliper.toml")).guide;
        }
        if (manifest_id.empty()) manifest_id = manifest_id_for(id);
        if (Error e = check_manifest_id(root / "instruments", manifest_id, id, named ? "args.manifest_id" : "args.id"))
            return CommandOutput::fail(e);
        std::optional<std::string> summary;
        // The manifest summary accepts one line of at most 200 code points.
        if (saved_blueprint.instrument.description &&
            saved_blueprint.instrument.description->find_first_of("\r\n") == std::string::npos &&
            command_code_points(*saved_blueprint.instrument.description) <= 200)
            summary = *saved_blueprint.instrument.description;
        const std::string name = saved_blueprint.instrument.title.value_or(id);
        if (touches_protected_file(blueprint_file.u8string()) || touches_protected_file(manifest.u8string()))
            return fail(caliper_codes::kInstrumentWriteFailed, "A saved instrument file is protected.", id);
        const auto manifest_data = manifest_text(manifest_id, name, version, summary, id + ".blueprint.toml", guide);
        if (!control.commit()) return CommandOutput{};  // Publication can create or replace files.
        if (!exists) {
            const SavedInstrument files{id, manifest_id, manifest_data, id + ".blueprint.toml", text};
            if (Error e = publish_instrument(root, files, false)) return CommandOutput::fail(e);
        } else if (auto ec = caliper_workspace::write_regular(root, blueprint_file.lexically_relative(root), text))
            return fail(caliper_codes::kInstrumentWriteFailed, "The blueprint file could not be written: " + ec.message(), blueprint_file.lexically_relative(root).generic_u8string());
        else if (auto ec = caliper_workspace::write_regular(root, manifest.lexically_relative(root), manifest_data))
            return fail(caliper_codes::kInstrumentWriteFailed, "The manifest could not be written: " + ec.message(), manifest.lexically_relative(root).generic_u8string());
        const auto path = blueprint_file.lexically_relative(root).generic_u8string();
        CommandJobs::Reply out = CommandOutput::ok(
            {{cmd::InstrumentSaveResult::kId, id},
             {cmd::InstrumentSaveResult::kManifest, manifest.lexically_relative(root).generic_u8string()},
             {cmd::InstrumentSaveResult::kBlueprint, path}});
        // Read the saved blueprints on the worker. Only the drain owns the live rings.
        out.apply = [draft = draft, id, path, text, title = saved_blueprint.instrument.title,
                     depths = saved_history_depths(root.u8string(), scope)](const DrainToken&, Session::Impl& owner, CommandOutput&) mutable {
            std::lock_guard<std::mutex> lock(owner.doc_mutex);
            auto& doc = owner.doc;
            // A Save As of an existing instrument writes a copy. An intervening
            // edit keeps its working text but compares against the saved bytes.
            if (doc && doc->id == draft->id && doc->instrument_id == draft->instrument_id &&
                (!doc->instrument_id || id == *doc->instrument_id)) {
                owner.edit_document();
                if (doc->blueprint.instrument.title == draft->blueprint.instrument.title)
                    doc->blueprint.instrument.title = title;
                const std::string key = working_key(*doc);
                doc->instrument_id = id;
                owner.move_instrument_state(key, id);
                doc->path = path;
                doc->saved_text = text;
                doc->saved_file_changed = false;
                owner.state_changed();
                if (!doc->staged) doc->display_working();
                owner.refresh_previews();
            }
            owner.saved_instruments_changed(std::move(depths));
        };
        return out;
    }, doc->id, overwrite);
}

CommandOutput Session::Impl::instrument_list(const CommandContext& ctx) {
    auto gather = [](const DrainToken&, Impl& owner, const CommandContext& request) {
        std::lock_guard<std::mutex> lock(owner.doc_mutex);
        // Occupied IDs serve the save dialog. Other callers need only the list.
        return std::make_tuple(owner.ws(), owner.doc ? std::make_shared<const Document>(*owner.doc) : nullptr,
                               bool_arg(request.invocation.args, cmd::InstrumentListArgs::kIncludeOccupied, false));
    };
    return jobs->prepare(*ctx.drain, ctx, gather, [](auto values, JobControl& control) -> CommandJobs::Reply {
        auto [root, draft, include_occupied] = std::move(values);
        std::optional<std::string> dirty;
        if (draft && draft->instrument_id && draft->dirty()) dirty = draft->instrument_id;
        std::error_code ec;
        caliper_workspace::WorkspaceLock workspace_lock(root, ec, {}, true, &control);
        if (ec) return fail(caliper_codes::kSessionIo, "The workspace is unavailable: " + ec.message());
        if (Error e = check_instrument_folder(root, "")) return CommandOutput::fail(e);
        std::set<std::string> originals;
        if (Error e = bundled_instruments(root, originals)) return CommandOutput::fail(e);
        std::vector<json> found;
        std::set<std::string> occupied;
        std::size_t seen = 0;
        for (fs::directory_iterator it(root / "instruments", ec), end; !ec && it != end; it.increment(ec)) {
            if (control.cancelled()) return CommandOutput{};
            if (++seen > kMaxInstrumentFolders) return fail(caliper_codes::kSessionTooLarge, "The instrument folder limit was exceeded.");
            const std::string id = it->path().filename().u8string();
            if (include_occupied && valid_id(id)) occupied.insert(id);
            std::error_code dec;
            if (!valid_id(id) || !fs::is_directory(it->symlink_status(dec))) continue;
            const fs::path manifest = it->path() / fs::u8path(id + ".caliper.toml");
            if (!fs::is_regular_file(fs::symlink_status(manifest, dec))) continue;
            ManifestInfo m = read_manifest(root, manifest);
            if (m.error || m.kind != "blueprint" || !plain_file_name(m.blueprint)) continue;
            const auto blueprint_path = it->path() / fs::u8path(m.blueprint);
            const auto status = fs::symlink_status(blueprint_path, dec);
            if (status.type() != fs::file_type::not_found && (dec || !fs::is_regular_file(status))) continue;
            auto updated = fs::is_regular_file(status) ? file_mtime_utc(blueprint_path.u8string()) : std::nullopt;
            if (!updated) updated = file_mtime_utc(manifest.u8string());
            found.push_back(
                {{"id", id},
                 {"title", m.name.empty() ? id : m.name},
                 {"path", it->path().lexically_relative(root).generic_u8string()},
                 {cmd::InstrumentListResult::kOrigin, originals.count(id) ? cmd::InstrumentListResult::kOriginBundled
                                                                          : cmd::InstrumentListResult::kOriginUser},
                 {"read_only", originals.count(id) != 0},
                 {"dirty", dirty == id},
                 {"updated_at", updated ? json(*updated) : json(nullptr)}});
        }
        if (ec) return fail(caliper_codes::kSessionIo, session_detail::kFolderListFailed);
        std::sort(found.begin(), found.end(), [](const json& x, const json& y) { return x["id"] < y["id"]; });
        json result{{"instruments", std::move(found)}};
        if (include_occupied) result["occupied_ids"] = occupied;
        return CommandOutput::ok(std::move(result));
    });
}

// One panel's data for the browser's blueprint page (panel_data.h); with
// `known` equal to the version, nothing is resolved.
CommandOutput Session::Impl::panel_data(const CommandContext& ctx) {
    const json& args = ctx.invocation.args;
    blueprint::Blueprint s;
    if (Error e = view_blueprint(str_arg(args, "instrument"), ctx.invocation.preview, &s)) return CommandOutput::fail(e);
    const std::string id = str_arg(args, "panel");
    // The session's values and kept steps belong to its open blueprint: a page
    // of that instrument reads them, a page of another saved instrument does not.
    const InstrumentHistory* selected = nullptr;
    ViewerInputs in;
    in.library = &PieceLibrary::builtin();
    in.workspace = workspace;
    {
        std::lock_guard<std::mutex> lock(doc_mutex);
        const std::string instrument = str_arg(args, "instrument");
        if (doc && (instrument.empty() || doc->instrument_id == instrument)) {
            in.values = &working->values;
            // A named instrument is the saved one, which the window shows while a staged edit waits.
            selected = instrument.empty() ? &working->open_history() : &working->history;
        }
    }
    // Keep the version probe, all slots and the cursor fields on the same inputs.
    std::optional<DataSources::Frame> frame;
    std::optional<InstrumentHistory> part;
    if (selected) {
        frame.emplace(sources, selected->history());
        part.emplace(*sources.frame_history(), selected->key());
        in.history = &*part;
    } else {
        frame.emplace(sources);
    }
    CursorState cursor = in.cursor();
    if (const auto step = args.find("cursor_step"); step != args.end()) {
        cursor.live = step->is_null();
        cursor.step = cursor.live ? cursor.latest : step->get<std::int64_t>();
    }
    in.requested_cursor = &cursor;
    auto* run = run_control.load();
    if (in.history && run) {
        const RunState run_now = run->state();
        in.run_attached = run_now.attached;
        if (run_now.attached) in.run_state = run_now.state;
    } else {
        in.run_attached = false;
    }
    const std::uint64_t revision = catalog->revision();
    if (!s.find_panel(id)) {
        // A control of the layout: its state, which the page shows.
        const blueprint::Control* c = s.find_control(id);
        if (!c)
            return fail(caliper_codes::kPanelNotFound,
                        "The blueprint has no panel " + id + "; blueprint.get lists them.", "args.panel");
        json r = control_data_result(s, *c, in, run_control.load(), "");
        const std::string version =
            panel_data_version(s, id, revision, std::hash<std::string>{}(r["data"].dump()));
        if (str_arg(args, "known") == version) return CommandOutput::ok(panel_data_unchanged(s, id, version));
        r["version"] = version;
        return CommandOutput::ok(std::move(r));
    }
    // The cursor goes into the version, so that a move of a held cursor
    // gives new data; for a scene panel, so do its programs and their
    // newest resources; for a ui panel, so do its UI piece, states and step.
    const ChainContext chain{in.values, in.history, cursor.step, cursor.live};
    const blueprint::Panel* panel = s.find_panel(id);
    const bool is_bound_text = panel->primitive == blueprint::Primitive::text && panel->options.bound_text.has_value();
    std::uint64_t generation = panel_generation(s, id, sources, &chain);
    json programs;
    json ui_piece;
    json ui_states;
    json ui_step;
    json cursor_info;
    json text_fields;
    bool is_ui = false;
    std::string digest;
    if (panel->primitive == blueprint::Primitive::scene) {
        programs = viewer_programs(s, id, in, &digest);
        cursor_info = viewer_cursor_info(in);
        generation ^= std::hash<std::string>{}(digest + "\n" + cursor_info.dump());
    } else if (panel->primitive == blueprint::Primitive::ui) {
        is_ui = true;
        ui_piece = viewer_ui_piece(s, id, in, &digest);
        bool has_draw_program = false;
        for (const blueprint::Program& p : s.programs) {
            if (!p.piece || p.panel.value_or("") != id) continue;
            const FoundPiece probe =
                find_piece(*in.library, in.workspace, s, p.piece->from, p.piece->name, p.piece->version);
            if (!probe.error && probe.piece.draw) {
                has_draw_program = true;
                break;
            }
        }
        std::string programs_digest;
        if (has_draw_program) {
            programs = viewer_programs(s, id, in, &programs_digest);
        }
        ui_states = json::object();
        for (const blueprint::StateVar& sv : s.states) {
            blueprint::Reference ref;
            ref.kind = blueprint::Reference::Kind::state;
            ref.target = sv.id;
            json v = in.values ? in.values->value(ref) : json();
            if (v.is_null()) v = blueprint::state_initial_value(sv);
            ui_states[sv.id] = std::move(v);
        }
        ui_step = nullptr;
        if (in.history) {
            const CursorState cur = in.cursor();
            if (!in.history->kept_steps().empty() || cur.latest > 0 || cur.step > 0)
                ui_step = cur.live ? cur.latest : cur.step;
        }
        cursor_info = viewer_cursor_info(in);
        std::string ui_hash_input =
            digest + "\n" + ui_states.dump() + "\n" + ui_step.dump() + "\n" + cursor_info.dump();
        if (!programs_digest.empty()) ui_hash_input += "\n" + programs_digest;
        if (in.run_state) ui_hash_input += "\nrun_state=" + *in.run_state;
        generation ^= std::hash<std::string>{}(ui_hash_input);
    } else if (is_bound_text) {
        text_fields = resolve_bound_text_fields(s, *panel->options.bound_text, in, run_control.load(), &sources);
        generation ^= std::hash<std::string>{}(text_fields.dump());
    }
    RunState attached_run;
    if (RunControl* rc = run_control.load()) attached_run = rc->state();
    const PageRun awaited = page_run(attached_run);
    const auto run_text = caliper::run_state_text(awaited.state);
    // No panel waits for a run that failed with no script attached, as on the app's page (ProjectLoading::run_failed()).
    const std::string failure = attached_run.attached ? std::string() : awaited.failure;
    // The source gate of the reply says what the panel waits for, thus the run goes into the version with the data.
    generation ^= std::hash<std::string>{}(
        std::to_string(static_cast<int>(caliper::run_phase(attached_run.attached, awaited.state))) + "\n" +
        (run_text ? run_text->title : std::string()) + "\n" + failure);
    const std::string version = panel_data_version(s, id, revision, generation);
    if (str_arg(args, "known") == version) return CommandOutput::ok(panel_data_unchanged(s, id, version));
    const auto data = resolve_panel(s, id, *store, options.resolve, &sources, &chain);
    json r = panel_data_result(s, data, revision, {}, attached_run.attached, awaited.state, failure);
    r["version"] = version;
    if (is_ui) {
        if (r["data"].is_object()) {
            r["data"]["ui_piece"] = std::move(ui_piece);
            if (!programs.is_null()) r["data"]["programs"] = std::move(programs);
            r["data"]["states"] = std::move(ui_states);
            r["data"]["step"] = std::move(ui_step);
            r["data"]["cursor_info"] = std::move(cursor_info);
            if (in.run_state) r["data"]["run_state"] = *in.run_state;
        }
    } else if (!programs.is_null()) {
        if (r["data"].is_object()) {
            r["data"]["programs"] = std::move(programs);
            r["data"]["cursor_info"] = std::move(cursor_info);
        }
    } else if (is_bound_text && r["data"].is_object()) {
        for (const auto& [name, field] : panel->options.bound_text->fields)
            if (const auto* binding = std::get_if<std::string>(&field))
                if (auto it = data.text_columns.find(*binding); it != data.text_columns.end()) text_fields[name] = it->second;
        r["data"]["fields"] = std::move(text_fields);
    }
    return CommandOutput::ok(std::move(r));
}

}  // namespace caliper_builder
