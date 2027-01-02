// The blueprint page of the app and of `caliper shot` (blueprint_page.h).
#include "app/pages/page_capture.h"
#include "app/builder/blueprint_page.h"

#include "app/builder/app_session.h"

#include "app/builder/chat_pane.h"

#if CALIPER_WITH_BUILDER
#include "app/platform/shortcuts.h"
#include "protocol/caliper_codes.gen.h"
#include "app/builder/agent_settings.h"
#include "app/builder/builder_pane.h"
#include "app/builder/session_builder_port.h"
#include "app/builder/panel_renderer.h"
#include "app/builder/save_prompt.h"
#include "app/builder/blueprint_page_layout.h"
#include "app/builder/inline_chat_app.h"
#include "app/builder/inline_chat_surface.h"
#include "runtime/instrument_host/instrument_blueprint.h"
#include "runtime/blueprint_runtime/blueprint_annotations.h"
#include "runtime/blueprint_runtime/blueprint_offscreen.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/blueprint_scene_shot.h"
#include "runtime/blueprint_runtime/instrument_draw.h"
#include "runtime/blueprint_runtime/stroke_evidence.h"
#include "runtime/scene/camera_defaults.h"
#include "runtime/draw/scene_compiler.h"
#include "runtime/live/live_scene.h"   // camera.get and camera.set read and move a panel's scene view
#include "core/stores/export_service.h"     // export_encode_png
#include "runtime/loading/loading_run.h"
#include "runtime/loading/load_frame.h"
#include "runtime/loading/view_loading.h"
#include "runtime/loading/workspace_loading.h"
#include "app/pages/instrument_page.h"      // JobsTray
#include "app/pages/host_status_items.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/ui/work_area.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_input.h"
#include "app/alive/alive_host.h"

#include <core/commands/command.h>
#include <core/session/context_bundle.h>
#include <core/session/evaluation_scope.h>
#include <core/session/session.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <future>
#include <map>
#include <optional>
#include <vector>
#endif

namespace caliper_host {

#if CALIPER_WITH_BUILDER

namespace cb = caliper_builder;

namespace {

// A workspace selects a folder ID. An installed blueprint opens from its file.
const InstrumentGuide* selected_guide(std::string_view id, std::string_view file = {}) {
    const auto* loader = LoadingRun::instruments();
    if (!loader || (id.empty() && file.empty())) return nullptr;
    for (int i = 0; i < loader->count(); ++i) {
        const auto& entry = loader->at(i);
        if (!entry.manifest.guide ||
            (entry.status != InstrumentStatus::Ready && entry.status != InstrumentStatus::Active)) continue;
        if (file.empty() ? loader->saved_id(entry) == id : entry.blueprint_path == file)
            return &*entry.manifest.guide;
    }
    return nullptr;
}

// The label of Open in browser in the page bar, and what the page says of it while the
// open blueprint has unsaved changes.
constexpr const char* kBrowserLabel = "Open in browser";
constexpr const char* kNewInstrumentLabel = "New Instrument";
using shortcuts::kNewInstrumentKey;
constexpr const char* kCommandPrompt = "\xe2\x80\xba";
constexpr float kCommandWidth = 240.0f;

bool any_popup_open() {
    return ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
}
constexpr const char* kBrowserNote = "the browser also shows the unsaved changes";

cb::CommandOutput scene_camera(const std::string& name, const nlohmann::json& args,
                               const cb::blueprint::Panel& panel, caliper_live_views::SceneView& view) {
    auto fail = [](const char* code, const std::string& message, const char* where = "") {
        return cb::CommandOutput::fail(cb::Error(code, message, where));
    };
    constexpr double kDeg = 180.0 / caliper_scene::kPi;
    auto orbit_json = [&](const caliper_scene::Orbit& o) {
        return nlohmann::json{{"target", {o.target[0], o.target[1], o.target[2]}},
                              {"distance", o.distance},
                              {"azimuth", o.azimuth * kDeg},
                              {"elevation", o.elevation * kDeg}};
    };
    const caliper_scene::Orbit* now = std::get_if<caliper_scene::Orbit>(&view.camera());
    if (!now) return fail(caliper_codes::kCommandNotAvailable, "The scene of " + panel.id + " is 2-D and has no orbit.");
    if (name == "camera.get") {
        nlohmann::json views = nlohmann::json::array();
        for (const cb::blueprint::SavedView& v : panel.options.views)
            views.push_back({{"name", v.name},
                             {"target", {v.target[0], v.target[1], v.target[2]}},
                             {"distance", v.distance},
                             {"azimuth", v.azimuth},
                             {"elevation", v.elevation}});
        return cb::CommandOutput::ok({{"orbit", orbit_json(*now)}, {"views", views}});
    }
    if (name != "camera.set") return fail(caliper_codes::kCommandUnknown, "The app does not answer " + name + ".");
    caliper_scene::Orbit next = *now;
    if (args.contains("view") && args["view"].is_string()) {
        const std::string want = args["view"].get<std::string>();
        const cb::blueprint::SavedView* found = nullptr;
        for (const cb::blueprint::SavedView& v : panel.options.views)
            if (v.name == want) found = &v;
        if (!found)
            return fail(caliper_codes::kCameraUnknownView, "The panel " + panel.id + " has no saved view " + want + ".", "args.view");
        for (int i = 0; i < 3; ++i) next.target[i] = found->target[size_t(i)];
        next.distance = found->distance;
        next.azimuth = found->azimuth / kDeg;
        next.elevation = found->elevation / kDeg;
    } else if (args.contains("orbit") && args["orbit"].is_object()) {
        const nlohmann::json& o = args["orbit"];
        if (auto t = o.find("target"); t != o.end() && t->is_array() && t->size() == 3)
            for (size_t i = 0; i < 3; ++i) next.target[i] = (*t)[i].get<double>();
        if (auto d = o.find("distance"); d != o.end() && d->is_number()) next.distance = d->get<double>();
        if (auto a = o.find("azimuth"); a != o.end() && a->is_number()) next.azimuth = a->get<double>() / kDeg;
        if (auto e = o.find("elevation"); e != o.end() && e->is_number()) next.elevation = e->get<double>() / kDeg;
    } else {
        return fail(caliper_codes::kCommandInvalidArgs, "camera.set takes view or orbit.", "args");
    }
    if (!view.set_orbit(next)) return fail(caliper_codes::kCommandInvalidArgs, "The orbit's distance is above 0.", "args.orbit");
    return cb::CommandOutput::ok({{"orbit", orbit_json(std::get<caliper_scene::Orbit>(view.camera()))}});
}

// Mixed panels use this window's scene backend. A panel with entities alone
// uses the given layer or its own offscreen canvas with the initial box fit.
class PanelRenderOffscreen final : public PanelRenderSeam,
                                   public std::enable_shared_from_this<PanelRenderOffscreen> {
public:
    using MixedSceneLookup = std::function<std::shared_ptr<caliper_live_views::SceneView>(
        std::uint64_t, const cb::blueprint::Panel&, const cb::PanelData&, bool, const BlueprintLiveHost&, std::string*)>;

    PanelRenderOffscreen(std::function<cb::Session*()> session, SceneLayer layer, MixedSceneLookup mixed)
        : session_(std::move(session)), mixed_(std::move(mixed)), scene_layer_(std::move(layer)) {}
    void unbind() override {
        ended_ = true;
        mixed_ = {};
        scene_layer_ = {};
        session_ = {};
        renderer_.reset();
        canvas_.reset();
    }
    cb::CommandOutput render_panel(const cb::blueprint::Blueprint& blueprint, const cb::PanelData& data, int width,
                                   int height) override {
        if (ended_) return unavailable();
        return exact([blueprint, data, width, height](PanelRenderOffscreen& owner, cb::Session* session) {
            const auto* panel = blueprint.find_panel(data.panel);
            if (panel && BlueprintRuntime::mixed_scene(*panel)) {
                if (!session || !owner.mixed_ || !data.render_document) return unavailable();
                std::string why;
                const auto view = owner.mixed_(data.render_document, *panel, data, data.private_view, owner.annotations_, &why);
                if (!view || !draw_mixed(*view, width, height, &why)) return scene_failed(why);
                std::vector<std::uint8_t> rgba;
                if (!view->read_pixels(&rgba, &why)) return scene_failed(why, SceneShotError::read);
                return encode(rgba, width, height);
            }
            if (panel && panel->primitive == cb::blueprint::Primitive::scene && !panel->entities.empty())
                return owner.render_entities(*panel, data, width, height);
            return panel_render_output(owner.renderer_->render_panel(blueprint, data, width, height));
        });
    }
    cb::CommandOutput staged_camera(cb::Session& session, const std::string& name, const nlohmann::json& args) override {
        if (ended_) return unavailable();
        const auto id = args.value("panel", std::string());
        const auto scene = session.staged_scene(id);
        if (!scene) return cb::CommandOutput::fail(cb::Error(
            caliper_codes::kPanelNotFound, "The staged blueprint has no panel " + id + ".", "args.panel"));
        if (scene->panel.primitive != cb::blueprint::Primitive::scene)
            return cb::CommandOutput::fail(cb::Error(caliper_codes::kCameraNotScenePanel,
                "The panel " + id + " is not a scene panel.", "args.panel"));
        if (scene->panel.entities.empty())
            return cb::CommandOutput::fail(cb::Error(caliper_codes::kCommandNotAvailable,
                "The staged scene " + id + " has no entities to draw off screen."));
        std::string why;
        if (BlueprintRuntime::mixed_scene(scene->panel)) {
            if (!mixed_) return unavailable();
            const auto view = mixed_(scene->document_id, scene->panel, scene->data, true, annotations(&session), &why);
            if (!view || !draw_mixed(*view, cb::kPanelRenderWidth, cb::kPanelRenderHeight, &why))
                return scene_failed(why);
            auto result = scene_camera(name, args, scene->panel, *view);
            save_staged_camera(session, *scene, name, *view, result);
            return result;
        }
        // Borrow the panel renderer's canvas if it has one. A query before the
        // first shot must leave the renderer free to select its own scene layer.
        auto local = canvas_ ? nullptr : BlueprintOffscreen::create(64, 64, 1.0f, &why);
        auto* canvas = canvas_ ? canvas_.get() : local.get();
        const auto open = canvas ? canvas->scene_layer() : BlueprintRuntime::SceneLayer{};
        if (!open) return cb::CommandOutput::fail(cb::Error(
            caliper_codes::kCommandNotAvailable, "The renderer has no offscreen scene backend. " + why));
        auto annotations = [&] {
            BlueprintLiveHost host;
            host.values = &session.values();
            host.history = &session.open_history();
            return host;
        };
        cb::CommandOutput result;
        auto camera = [&](caliper_live_views::SceneView& view) {
            result = scene_camera(name, args, scene->panel, view);
            save_staged_camera(session, *scene, name, view, result);
        };
        const auto shot = draw_entity_scene(open, scene->panel, scene->data, cb::kPanelRenderWidth, cb::kPanelRenderHeight,
                                            SceneShotMode::panel, annotations, why, camera);
        if (shot.error != SceneShotError::none) return cb::CommandOutput::fail(cb::Error(
            caliper_codes::kPanelRenderFailed, "The scene could not be drawn: " + why + "."));
        return result;
    }
    cb::CommandOutput check_blueprint(const cb::blueprint::Blueprint& blueprint, const std::vector<cb::PanelData>& panels,
                                      int width, int height, const cb::BlueprintCheckOptions& options) override {
        if (ended_) return unavailable();
        // The replay options normally borrow the unresolved blueprint from the handler.
        auto raw = options.raw_blueprint ? std::make_shared<cb::blueprint::Blueprint>(*options.raw_blueprint) : nullptr;
        return exact([blueprint, panels, width, height, options, raw](PanelRenderOffscreen& owner, cb::Session*) {
            auto check = options;
            check.raw_blueprint = raw.get();
            return blueprint_check_output(owner.renderer_->check_blueprint(blueprint, panels, width, height, check));
        });
    }

private:
    using Draw = std::function<cb::CommandOutput(PanelRenderOffscreen&, cb::Session*)>;

    cb::CommandOutput exact(Draw draw) {
        auto* session = session_ ? session_() : nullptr;
        if (!session || !session->queue().can_suspend_read()) {
            return render(draw, session, session ? &session->values() : nullptr,
                          session ? &session->open_history() : nullptr);
        }
        // The session can move to another instrument while the worker owns a request.
        const auto open = session->open_blueprint();
        std::shared_ptr<cb::ValueStore> values = session->values().clone();
        std::shared_ptr<cb::StepHistorySource> history = session->open_history().copy();
        cb::CommandOutput out;
        out.read = std::make_shared<cb::CommandOutput::Read>();
        auto programs = std::make_shared<caliper_draw::SceneCheck>(out.read->ready);
        out.read->resume = [weak = weak_from_this(), session, workspace = session->workspace(),
                            document = open ? open->document_id : 0, values, history, programs,
                            draw = std::move(draw)]() -> std::optional<cb::CommandOutput> {
            auto owner = weak.lock();
            if (!owner || !owner->session_ || owner->session_() != session || session->workspace() != workspace)
                return cb::CommandOutput::fail(cb::Error(caliper_codes::kCommandCancelled, "The workspace changed."));
            const auto current = session->open_blueprint();
            if ((current ? current->document_id : 0) != document)
                return cb::CommandOutput::fail(cb::Error(caliper_codes::kCommandCancelled, "The instrument changed."));
            caliper_draw::SceneCheck::Scope turn(*programs);
            auto image = owner->render(draw, session, values.get(), history.get());
            if (caliper_draw::SceneCheck::pending()) return std::nullopt;
            return image;
        };
        if (auto image = out.read->resume()) return std::move(*image);
        return out;
    }

    cb::CommandOutput render(const Draw& draw, cb::Session* session, cb::ValueStore* values,
                             cb::StepHistorySource* history) {
        renderer_->set_instrument_state(values, history, session ? &session->data_sources() : nullptr);
        renderer_->set_workspace(session ? session->workspace() : std::string());
        annotations_.values = values;
        annotations_.history = history;
        auto image = draw(*this, session);
        annotations_ = {};
        renderer_->set_instrument_state(nullptr, nullptr, nullptr);
        return image;
    }

    static cb::CommandOutput unavailable() {
        return cb::CommandOutput::fail(cb::Error(caliper_codes::kCommandNotAvailable,
            "The panel renderer has no window binding."));
    }
    static cb::CommandOutput scene_failed(const std::string& why, SceneShotError stage = SceneShotError::draw) {
        const std::string reason = why.empty() ? "The live scene or the instrument entities are not ready" : why;
        return cb::CommandOutput::fail(cb::Error(caliper_codes::kPanelRenderFailed,
            scene_shot_refusal(stage, "The scene", reason)));
    }
    static BlueprintLiveHost annotations(cb::Session* session) {
        BlueprintLiveHost host;
        host.values = session ? &session->values() : nullptr;
        host.history = session ? &session->open_history() : nullptr;
        return host;
    }
    static bool draw_mixed(caliper_live_views::SceneView& view, int width, int height, std::string* why) {
        if (!view.render(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
                         1.0f, 0xff161616u, why)) return false;
        return view.complete_scene();
    }
    static cb::CommandOutput encode(const std::vector<std::uint8_t>& rgba, int width, int height) {
        PanelPng png;
        png.width = width;
        png.height = height;
        if (!export_encode_png(rgba.data(), std::uint32_t(width), std::uint32_t(height), &png.png))
            return scene_failed("The panel's image could not be encoded as PNG");
        return panel_render_output(png);
    }
    static void save_staged_camera(cb::Session& session, const cb::Session::StagedScene& scene,
                                   const std::string& name, const caliper_live_views::SceneView& view,
                                   cb::CommandOutput& result) {
        if (result.error || name != "camera.set") return;
        const auto& orbit = std::get<caliper_scene::Orbit>(view.camera());
        constexpr double degrees = 180.0 / caliper_scene::kPi;
        cb::blueprint::SavedView saved;
        for (int i = 0; i < 3; ++i) saved.target[i] = orbit.target[i];
        saved.distance = orbit.distance;
        saved.azimuth = orbit.azimuth * degrees;
        saved.elevation = orbit.elevation * degrees;
        if (!session.set_staged_orbit(scene.document_id, scene.panel.id, std::move(saved)))
            result = cb::CommandOutput::fail(cb::Error(caliper_codes::kHistoryConflict, "The staged instrument changed."));
    }
    cb::CommandOutput render_entities(const cb::blueprint::Panel& panel, const cb::PanelData& data, int width,
                                      int height) {
        auto refuse = [](const std::string& why) {
            return cb::CommandOutput::fail(cb::Error(caliper_codes::kPanelRenderFailed, why));
        };
        std::string why;
        if (!scene_layer_ && !canvas_) {
            canvas_ = BlueprintOffscreen::create(64, 64, 1.0f, &why);
            if (!canvas_) return refuse(scene_shot_refusal(SceneShotError::setup, "The scene", why));
            scene_layer_ = canvas_->scene_layer();
        }
        if (!scene_layer_) return refuse("The renderer has no offscreen scene backend.");
        auto annotations = [&] { return annotations_; };
        const auto shot = draw_entity_scene(scene_layer_, panel, data, width, height, SceneShotMode::panel, annotations, why);
        if (shot.error != SceneShotError::none) return refuse(scene_shot_refusal(shot.error, "The scene", why));
        PanelPng png;
        png.width = width;
        png.height = height;
        if (!export_encode_png(shot.rgba.data(), uint32_t(width), uint32_t(height), &png.png))
            return refuse("The panel's image could not be encoded as PNG.");
        return panel_render_output(png);
    }

    std::function<cb::Session*()> session_;
    MixedSceneLookup mixed_;
    bool ended_ = false;
    std::unique_ptr<OffscreenPanelRenderer> renderer_ = std::make_unique<OffscreenPanelRenderer>();
    BlueprintLiveHost annotations_;
    std::unique_ptr<BlueprintOffscreen> canvas_;   // fallback when the caller gives no layer
    SceneLayer scene_layer_;
};

}  // namespace

struct BlueprintPage::Impl {
    explicit Impl(bool live_pieces) : runtime(std::make_unique<BlueprintRuntime>(*textures, live_pieces)) {}

    std::vector<std::weak_ptr<PanelRenderSeam>> panel_renderers;
    void unbind_renderers() {
        for (const auto& renderer : panel_renderers)
            if (const auto held = renderer.lock()) held->unbind();
        panel_renderers.clear();
    }

    std::unique_ptr<BlueprintTextures> textures = std::make_unique<BlueprintTextures>();
    std::unique_ptr<BlueprintRuntime> runtime;
    cb::Session* bound = nullptr;

    // A command that a piece sent, until the queue completes its result: the frame thread looks at
    // each one once a frame without waiting, and the runtime shows a refusal in the panel's notice.
    struct PieceCommand {
        std::string panel, name;
        std::uint64_t generation = 0;
        std::shared_future<cb::CommandResult> result;
        bool combined = false;
        std::string evaluation_lane;
        cb::CommandInvocation poll;
        stroke::Receipt receipt;
    };
    std::vector<PieceCommand> piece_commands;
    void note_piece_commands(cb::Session& session, bool linked = false) {
        for (auto it = piece_commands.begin(); it != piece_commands.end();) {
            if (bool(it->receipt) != linked) {
                ++it;
                continue;
            }
            const auto state = stroke::Controller::command_state(*runtime, it->poll, it->receipt, it->generation);
            // A retired display cannot receive a notice. Its original
            // request still needs the terminal poll on this attachment.
            if (state == stroke::CommandState::retired && (!it->combined || !frame || !frame->page ||
                frame->page->run_attachment != it->poll.evaluation_attachment ||
                frame->page->run != it->poll.evaluation_run)) {
                it = piece_commands.erase(it);
                continue;
            }
            if (it->result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                ++it;
                continue;
            }
            const auto& result = it->result.get();
            if (!it->evaluation_lane.empty() && stroke::advance_evaluation(it->poll, it->receipt, result)) {
                it->result = session.queue().submit(it->poll);
                ++it;
                continue;
            }
            // The combined watch owns its notice. The terminal poll still updates its receipt.
            if (state == stroke::CommandState::current && !it->combined)
                session.note_page_command(it->panel, it->name, result.error);
            it = piece_commands.erase(it);
        }
    }

    // A command that a control of the page sent, until the queue completes its result.
    struct ControlCommand {
        std::string control, name;
        std::uint64_t generation = 0, window_command = 0;
        std::future<cb::CommandResult> result;
    };
    std::vector<ControlCommand> control_commands;
    // The queue of the session is the one command path. A result arrives at a later drain, and a
    // refusal shows on the control that the person used.
    void send_control_commands(cb::Session& session) {
        for (auto& command : runtime->take_control_commands()) {
            ControlCommand sent{command.source_panel, command.name, runtime->blueprint_generation(), command.window_command, {}};
            sent.result = session.queue().submit(std::move(command));
            control_commands.push_back(std::move(sent));
        }
    }
    void note_control_commands(cb::Session* session) {
        for (auto it = control_commands.begin(); it != control_commands.end();) {
            if (it->result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                ++it;
                continue;
            }
            const auto result = it->result.get();
            runtime->note_command_answer(it->control, it->window_command, &result);
            const bool piece_write = it->window_command > 0;
            if (session && it->generation == runtime->blueprint_generation())
                session->note_page_command(it->control, it->name, result.error, piece_write);
            else if (!session)
                runtime->note_command_result(it->control, it->name, result, it->generation, piece_write);
            it = control_commands.erase(it);
        }
    }

    uint64_t opens_taken = 0;               // AppSession::blueprints_opened() at the last take_open()
    uint64_t agent_opens_taken = 0;         // AppSession::agent_blueprints_opened() then
    bool opened_by_agent = false;           // every open the last take_open() took was an agent's
    std::shared_ptr<const cb::PageBlueprint> document;
    std::shared_ptr<const cb::FrameSnapshot> frame;
    bool drew_draft = false;                // the last frame drew the Builder's draft and not the displayed instrument
    std::string pad_instrument;             // the displayed instrument of the last frame, empty for a draft and a file

    std::string title;
    std::string instrument_id;
    std::string workspace;
    size_t panels = 0, sources = 0;
    bool has_blueprint = false;
    bool dirty = false;
    bool restore_loading = false;
    bool live_sources = false;
    ProjectLoading load;
    ImRect launch_overlay_area;
    std::optional<LoadSurface> run_status;
    std::string opening_instrument;
    std::string blueprint_file;
    std::optional<LoadProgress> opening_progress;
    bool layout_locked = false;
    std::string clicked_tab, tab_target;
    std::function<void()> new_instrument;   // set_new_instrument()
    std::function<void()> run;              // set_run_control()
    bool run_again = false;
    cb::PageStop stop;                      // set_run_stop()
    std::function<void()> stop_run;
    std::string project_name;               // set_project_name()
    bool no_instruments = false;            // the project has no saved instrument (its tabs are empty)
    std::shared_ptr<const std::string> tab_choice;  // Home cancels a choice even if the save question still waits.
    std::shared_future<cb::CommandResult> tab_navigation;

    bool tab_request = false;
    std::shared_ptr<const cb::blueprint::Blueprint> from_file;   // owned by this window until leave()
    // The open blueprint's saved instrument in the workspace (instruments/<id>/), "" while
    // it was never saved: what Open in browser shows.
    std::string saved_id;
    // The page's named rectangles for the input driver (item_rect()), as the
    // last frame drew them: "panel:<id>", "remove:<id>" (the × on a panel's
    // strip) and "menu:remove" (Remove panel in a panel's menu).
    std::map<std::string, ImRect> items;
    std::vector<std::string> changed_inputs;
    bool layout_settled = false;
    std::string remove_request;   // the × clicked this frame, removed after drawing
    std::string menu_request;     // a panel right-clicked this frame
    std::string menu_panel;       // the panel whose menu is open

    std::shared_future<cb::CommandResult> request;       // the last instrument.open
    // New and Open can have separate reviews. Each cursor follows one ID,
    // including the replacement of a card whose content changed.
    struct Review {
        std::string id;
        std::optional<std::uint64_t> cursor;
    } open_review, new_review;
    std::shared_future<cb::CommandResult> request_new_f; // the last blueprint.new, apart, so an open never drops it
    std::string request_error;
    bool new_done = false;         // a blueprint.new succeeded since the last take_new()

    PanelOverlay panel_overlay;
    std::string focused;   // the focused panel's id, "" for none

    // The widget agent's inline surface (inline_chat_surface.h), made at the
    // first ⌘K on a panel, with the agent the app has (inline_chat_app.h).
    std::unique_ptr<InlineWidget> widget;
    bool hidden = false;
    ChatPane* chat = nullptr;   // the side chat, when the app has one
    // Open in browser (set_open_in_browser()), and its last refusal.
    std::function<std::string(const std::string&)> open_in_browser;
    std::string browser_why;
    std::string browser_given;   // the saved instrument whose link went out
    // A fact of the app beside the page's own: the status bar shows its title, with the text as the tooltip.
    std::string status_title, status_note;
    // The names of a catalog source's dims, for the builder's Properties.
    std::function<std::vector<std::string>(const std::string&)> dim_names;
    ApiFiles api_files;         // the sidecar's own API file
    std::string widget_api_file;
    bool widget_ready = false;  // the agent could start when it was made

    // Drops the inline surface and ends its sidecar's token.
    void drop_widget() {
        widget.reset();
        if (!widget_api_file.empty() && api_files.revoke) api_files.revoke(widget_api_file);
        widget_api_file.clear();
    }
    AgentSettings* settings = nullptr;   // the widget agent's settings, when the app has them
    int widget_revision = -1;            // the settings' revision the widget's agent was made with
    AppSession* app = nullptr;           // the app's session, from the last bind()
    struct PendingOllama {
        bool active = false;
        WidgetTarget target;
        std::string text;
    } pending_ollama;

    // Applies a deferred Use Ollama click from the inline surface safely
    // outside WidgetSurface::overlay(): saves the Ollama preset and re-opens
    // ⌘K ready to prompt when a model was found, or opens settings otherwise.
    void apply_pending_ollama(AppSession& session) {
        if (!pending_ollama.active) return;
        const WidgetTarget target = std::move(pending_ollama.target);
        const std::string text = std::move(pending_ollama.text);
        pending_ollama = {};
        if (!settings || !settings->accept_ollama_offer()) return;
        if (settings->state().empty()) {
            open_widget_target(session, target);
            if (widget && !text.empty()) widget->surface().set_text(text);
        } else {
            settings->set_open(true);
        }
    }

    // A changed setting applies at once: the inline prompt closes as Close
    // closes it (a running turn is cancelled, a preview discarded) while its
    // session is the app's, and is forgotten without a command otherwise; then
    // the agent goes, so its sidecar ends with the key in its environment and
    // its token is revoked. The next ⌘K makes the agent from the settings.
    void retire_widget() {
        if (!widget) return;
        if (bound && app && app->session() == bound) widget->surface().close();
        else widget->surface().abandon();
        drop_widget();
        if (runtime) install_overlay();
    }

    // The builder pane over the bound session (builder_pane.h), made with it;
    // build mode is its own.
    std::unique_ptr<BuilderPane> builder;
    std::function<bool(const std::string&, std::function<void()>)> save_copy;
    bool building() const { return builder && builder->build_mode() && !from_file; }

    // ⌘K on a panel: the prompt for the panel, or for its selection when it
    // has one (blueprint_runtime.h, BlueprintSelection), with the selected rows.
    void open_widget(AppSession& app, const std::string& panel) {
        const BlueprintSelection& sel = runtime->selection();
        if (!sel.empty() && sel.panel == panel) {
            if (const PreparedPanel* p = runtime->prepared(panel)) {
                const BlueprintSelectionRows rows = blueprint_selection_rows(*p, sel, 1000);
                cb::WidgetSelection ws;
                ws.kind = sel.kind == BlueprintSelection::Kind::points ? "points" : "range";
                ws.columns = rows.columns;
                ws.rows = nlohmann::json::array();
                for (const auto& row : rows.rows) {
                    nlohmann::json cells = nlohmann::json::array();
                    for (double v : row) cells.push_back(std::isfinite(v) ? nlohmann::json(v) : nlohmann::json(nullptr));
                    ws.rows.push_back(std::move(cells));
                }
                const std::string x = rows.columns.empty() ? "x" : rows.columns.front();
                ws.range = {{x, {sel.x0, sel.x1}}};
                if (sel.kind == BlueprintSelection::Kind::points && rows.columns.size() > 1)
                    ws.range[rows.columns[1]] = {sel.y0, sel.y1};
                open_widget_target(app, WidgetTarget::for_selection(panel, std::move(ws)));
                return;
            }
        }
        open_widget_target(app, WidgetTarget::for_panel(panel));
    }

    struct ChatDraft {
        WidgetChatRequest request;
        cb::ContextBundleRead read;
        std::shared_ptr<const cb::OpenBlueprint> open;
    };
    std::optional<ChatDraft> draft;

    void deliver_draft() {
        if (!draft || !chat) return;
        if (auto bundle = draft->read()) {
            chat_pane_handoff(*chat, draft->request, *bundle, draft->open ? &draft->open->blueprint : nullptr);
            draft.reset();
        }
    }

    void open_widget_target(AppSession& app, const WidgetTarget& target) {
        if (!bound || from_file) return;
        // Settings changed since the agent was made (set_agent_settings()
        // retires it at each change; this catches a change it did not see).
        if (widget && settings && settings->revision() != widget_revision) retire_widget();
        // The cause that kept the agent from its start can be gone.
        if (widget && !widget_ready) retire_widget();
        if (!widget) {
            InlineWidget::Options o;
            o.session = bound;
            cb::Error refused, none;
            widget_api_file = api_files.issue ? api_files.issue(&refused) : std::string();
            AppWidgetEnv env = app_widget_env(hidden, app.workspace(), widget_api_file);
            env.api_error = refused;
            if (settings) env.live_attached = settings->options().live_attached;
            o.agent = make_app_widget_agent(env, &none);
            widget_ready = none.ok();
            if (!widget_ready && !widget_api_file.empty()) {   // no sidecar runs: its token ends now
                if (api_files.revoke) api_files.revoke(widget_api_file);
                widget_api_file.clear();
            }
            widget_revision = settings ? settings->revision() : -1;
            if (settings) {
                // The bundle takes at most a quarter of the model's context
                // length, and no render for a model that reads no images.
                const AgentCapabilities caps = settings->capabilities();
                if (caps.context && *caps.context > 0) o.bundle.context_tokens = (std::uint64_t)*caps.context;
                if (caps.vision && !*caps.vision) o.bundle.vision = false;
            }
            o.hooks.open_settings = [this] {
                if (settings) settings->set_open(true);
            };
            o.hooks.ollama_available = [this] { return settings && settings->has_ollama_offer(); };
            o.hooks.use_ollama = [this] {
                if (!settings || !settings->has_ollama_offer() || !widget) return;
                pending_ollama.active = true;
                pending_ollama.target = widget->surface().target();
                pending_ollama.text = widget->surface().text();
            };
            // Ask in Chat delivers a draft when the context reads end.
            o.hooks.ask_in_chat = [this](const WidgetChatRequest& r) {
                if (!chat || !bound) return;
                cb::ContextBundleOptions bo;
                bo.vision = false;
                draft = ChatDraft{r, cb::read_context_bundle(*bound, r.target.to_builder(), bo),
                                  frame ? frame->editor.document : nullptr};
            };
            widget = std::make_unique<InlineWidget>(std::move(o));
            widget->attach(*runtime);
            install_overlay();   // the page's, which calls the widget's
        }
        widget->surface().open(target);
    }

    // The page's command input, which ⌘K opens when no panel is focused:
    // a ruled line in the page bar that finds a panel by its title as you
    // type and focuses it, and Enter opens that panel's inline prompt.
    bool command_open = false;
    bool command_focus = false;
    std::string command;

    // The first shown panel whose title or id holds every word of `text`.
    std::string find_panel(const std::string& text) const {
        auto lower = [](std::string x) {
            for (char& c : x) c = (char)std::tolower((unsigned char)c);
            return x;
        };
        std::vector<std::string> words;
        {
            std::string w;
            for (char c : lower(text) + " ") {
                if (std::isspace((unsigned char)c)) {
                    if (!w.empty()) words.push_back(w);
                    w.clear();
                } else {
                    w += c;
                }
            }
        }
        if (words.empty()) return {};
        for (const auto& lp : runtime->layout().panels) {
            const PreparedPanel* p = runtime->prepared(lp.id);
            const std::string hay = lower(lp.id) + "\n" + (p ? lower(p->title) : std::string());
            bool all = true;
            for (const auto& w : words) all = all && hay.find(w) != std::string::npos;
            if (all) return lp.id;
        }
        return {};
    }

    bool widget_open() const {
        if (!widget) return false;
        const WidgetState st = widget->surface().state();
        return st != WidgetState::idle && st != WidgetState::applied;
    }

    // Whether the person can remove the panel `id` from the page (the × on
    // its strip, its menu, ⌫): a panel of the open blueprint, not one drawn from
    // a file, and nothing proposed on the page. While the inline prompt is
    // open, or a ⌘K preview is shown, no panel is offered: the preview's
    // panels are only proposed, and removing the panel a preview is on
    // would leave the preview pointing at nothing; Accept or Reject first.
    bool can_remove(const std::string& id) const {
        if (!builder || !has_blueprint || from_file || widget_open() || !runtime) return false;
        if (runtime->has_blueprint_preview() || runtime->has_preview(id)) return false;
        const auto& shown = runtime->blueprint();   // the open blueprint as the page shows it
        if (!shown || shown->instrument.layout_locked.value_or(false)) return false;
        const cb::blueprint::Panel* panel = shown->find_panel(id);
        return panel != nullptr && panel->closable.value_or(true);
    }

    static ImRect remove_bounds(const BlueprintPanelFrame& f, const BlueprintLook& look) {
        const bool strip = f.header.GetHeight() >= 1.0f;
        const float side = strip ? f.header.GetHeight() : std::round(22.0f * look.text_scale);
        const ImVec2 corner = strip ? ImVec2(f.header.Max.x, f.header.Min.y) : ImVec2(f.rect.Max.x, f.rect.Min.y);
        return ImRect(ImVec2(corner.x - side, corner.y), ImVec2(corner.x, corner.y + side));
    }

    // The × on a panel's strip, at its right end (a tab's panel, whose tab
    // carries the title, at its top right corner), drawn while the pointer
    // is over the panel; a click removes the panel after the frame is drawn,
    // and a right click on the panel, released without a drag, opens its menu.
    // Inside the panel's own window, after its content.
    void remove_control(const BlueprintPanelFrame& f) {
        if (f.preview || !can_remove(f.id)) return;
        const BlueprintLook L = house_blueprint_look();
        const float s = L.text_scale;
        const ImRect x = remove_bounds(f, L);
        items["remove:" + f.id] = x;
        if (building()) builder->claim_canvas(BlueprintRect{x.Min.x, x.Min.y, x.GetWidth(), x.GetHeight()});
        // The cursor stays after the button: moving it back past the panel's
        // content with nothing submitted there is an error in ImGui. The button
        // is in a child window of its own, which takes the presses over it: the
        // × of a panel without a title strip lies over the content, where a
        // scene's picture, drawn before it, would take them otherwise.
        ImGui::SetCursorScreenPos(x.Min);
        ImGui::PushID(f.id.c_str());
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        bool clicked = false, on_x = false;
        if (ImGui::BeginChild("##panel.remove.child", x.GetSize(), ImGuiChildFlags_None,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                  ImGuiWindowFlags_NoBackground)) {
            clicked = caliper_ui::pressed("remove:" + f.id, ImGui::InvisibleButton("##panel.remove", x.GetSize()));
            on_x = ImGui::IsItemHovered();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopID();
        const bool menu = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
        const bool over =
            !menu &&
            ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem | ImGuiHoveredFlags_ChildWindows) &&
            ImGui::IsMouseHoveringRect(f.rect.Min, f.rect.Max);
        if (over || on_x) {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(x.Min, x.Max, on_x ? L.plate_hover : L.plate);
            const ImVec2 c = x.GetCenter();
            const float a = std::round(4.0f * s);
            const ImU32 ink = on_x ? L.accent : L.secondary;
            dl->AddLine(ImVec2(c.x - a, c.y - a), ImVec2(c.x + a, c.y + a), ink, std::max(1.0f, std::round(1.5f * s)));
            dl->AddLine(ImVec2(c.x - a, c.y + a), ImVec2(c.x + a, c.y - a), ink, std::max(1.0f, std::round(1.5f * s)));
            if (on_x) ImGui::SetTooltip("Remove panel");
        }
        if (clicked) remove_request = f.id;
        if (caliper_ui::ControlPress::take("panel-actions:" + f.id)) menu_request = f.id;
        // A right click opens the menu when it is released without a drag, as the live scene's
        // camera menu does: a right press on a scene panel starts a pan, and a menu opened by that
        // press would take the next press, which then moves no camera.
        // On a picture whose right drag turns a camera (a scene panel's picture, a 3-D points box),
        // without a drag means as the camera decides that its press was a click, which then puts the
        // camera back (live/camera_drag.h): the pointer stayed within the click's tolerance of the
        // press all along, so a right drag that went farther opens no menu, also when it came back.
        // Elsewhere (a chart, a table, the title strip) it means within ImGui's drag threshold.
        // The release frame's own move is not in ImGui's drag distance yet, so the distance from the
        // press to the pointer is checked too: a quick flick that ends in its last move is a drag.
        const ImGuiIO& io = ImGui::GetIO();
        if (over && (ImGui::IsMouseReleased(ImGuiMouseButton_Right) ||
                     (io.MouseReleased[ImGuiMouseButton_Right] && caliper_ui::UiPieceInput::owns_body_button_in(
                         *ImGui::GetCurrentContext(), ImGuiMouseButton_Right, *ImGui::GetCurrentWindowRead())))) {
            const ImVec2 press = io.MouseClickedPos[ImGuiMouseButton_Right];
            const float dx = io.MousePos.x - press.x, dy = io.MousePos.y - press.y;
            const bool camera = runtime && runtime->camera_area(f.id, press.x, press.y);
            const bool click =
                camera ? caliper_scene::camera_press_is_click(
                             std::max(io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Right], dx * dx + dy * dy))
                       : !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Right) &&
                             dx * dx + dy * dy <= io.MouseDragThreshold * io.MouseDragThreshold;
            if (click) menu_request = f.id;
        }
    }

    // A panel's menu, opened by a right click on it: Remove panel. In the
    // page's window, after the panels, in the house style of the pane's menus.
    void panel_menu() {
        if (!menu_request.empty()) {
            menu_panel = menu_request;
            menu_request.clear();
            ImGui::OpenPopup("##panel.menu");
        }
        const BlueprintLook L = house_blueprint_look();
        const float s = L.text_scale;
        ImGui::PushStyleColor(ImGuiCol_PopupBg, L.deep);
        ImGui::PushStyleColor(ImGuiCol_Border, L.rule);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, std::round(4.0f * s)));
        if (ImGui::BeginPopup("##panel.menu")) {
            const float row = std::round(26.0f * s), w = std::round(160.0f * s), pad = std::round(10.0f * s);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const ImRect r(at, ImVec2(at.x + w, at.y + row));
            const bool ok = can_remove(menu_panel);
            const bool click = caliper_ui::pressed("menu:remove", ImGui::InvisibleButton("##panel.menu.remove", r.GetSize()), ok);
            items["menu:remove"] = r;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            if (ok && ImGui::IsItemHovered()) dl->AddRectFilled(r.Min, r.Max, L.plate_hover);
            dl->AddText(L.ui, L.ui_size, ImVec2(r.Min.x + pad, r.Min.y + std::round((row - L.ui_size) * 0.5f)),
                        ok ? L.text : L.faint, "Remove panel");
            if (click && ok) {
                remove_request = menu_panel;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        } else {
            menu_panel.clear();
            items.erase("menu:remove");
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
    }

    // The panel the × or the menu asked to remove, now that nothing draws it.
    void take_remove() {
        if (remove_request.empty()) return;
        const std::string id = remove_request;
        remove_request.clear();
        if (can_remove(id) && builder->remove_panel(id) && focused == id) focused.clear();
    }

    // camera.get and camera.set (design/instrument-interface.md, Commands): the orbit of the
    // scene view that a scene panel shows, in degrees, and its saved views; a move stays for the
    // session, as a person's does.
    cb::CommandOutput camera_command(const std::string& name, const nlohmann::json& args) {
        auto fail = [](const char* code, const std::string& message, const char* where = "") {
            return cb::CommandOutput::fail(cb::Error(code, message, where));
        };
        const std::string panel = args.value("panel", std::string());
        const std::optional<cb::blueprint::Blueprint>& blueprint = runtime->blueprint();
        const cb::blueprint::Panel* p = blueprint ? blueprint->find_panel(panel) : nullptr;
        if (!p) return fail(caliper_codes::kPanelNotFound, "The open blueprint has no panel " + panel + ".", "args.panel");
        if (p->primitive != cb::blueprint::Primitive::scene)
            return fail(caliper_codes::kCameraNotScenePanel, "The panel " + panel + " is not a scene panel.", "args.panel");
        caliper_live_views::SceneView* view = runtime->scene_view_of(panel);
        if (!view)
            return fail(caliper_codes::kCommandNotAvailable,
                        "The scene panel " + panel + " has no scene view yet: it draws when the page shows it.");
        return scene_camera(name, args, *p, *view);
    }

    // The window receives immutable pages and submits changes to the session.
    void bind(AppSession& app) {
        if (this->app != &app)
            app.set_camera_seam([this](const std::string& name, const nlohmann::json& args) {
                return camera_command(name, args);
            });
        this->app = &app;
        if (workspace.empty()) workspace = app.workspace_name();
        cb::Session* s = app.session();
        if (s == bound) return;
        runtime->set_instruments(s ? &s->events() : nullptr, nullptr);
        runtime->set_evaluations(nullptr, {});
        draft.reset();
        if (widget) {
            // Its session has gone or changed: the surface forgets its
            // preview without a command to it, then detaches.
            widget->surface().abandon();
            drop_widget();
            install_overlay();
        }
        load = ProjectLoading{};
        run_status.reset();
        if (has_blueprint) {
            runtime->clear_blueprint();
            has_blueprint = false;
        }
        piece_commands.erase(std::remove_if(piece_commands.begin(), piece_commands.end(),
            [](const auto& command) { return command.combined; }), piece_commands.end());
        control_commands.clear();   // The controls of the next session did not send them.
        bound = s;
        if (s && from_file) {
            s->show_window_file(from_file);
            show(*from_file, std::nullopt);
        }
        document.reset();
        frame.reset();
        builder.reset();
        if (s) {
            AppSession* a = &app;
            auto port = std::make_unique<SessionBuilderPort>(*s);
            port->set_dim_names([this](const std::string& id) {
                return dim_names ? dim_names(id) : std::vector<std::string>();
            });
            BuilderPane::Options options;
            options.piece_files_revision = [a] { return a->piece_files_revision(); };
            builder = std::make_unique<BuilderPane>(std::move(port), std::move(options));
            builder->set_save_copy(save_copy);
            builder->set_layout_rule(blueprint_page_layout_rule);
            // ⌘K in the builder: a dropped file's row and a property's row, a
            // panel's or a blueprint source's, open the inline prompt there, and it
            // is drawn under that row.
            BuilderPane::WidgetHooks hooks;
            hooks.open_file = [this, a](const std::string& loader, const std::vector<std::string>& catalog,
                                        const std::string& anchor) {
                open_widget_target(*a, WidgetTarget::for_dropped_file(loader, catalog, anchor));
            };
            hooks.open_property = [this, a](const std::string& panel, const std::string& source, const std::string& path) {
                open_widget_target(*a, WidgetTarget::for_property(panel, source, path));
            };
            hooks.height = [this](const std::string& anchor, float w) {
                return widget ? widget->surface().row_height(anchor, w) : 0.0f;
            };
            hooks.draw = [this](const std::string& anchor, const BlueprintRect& r) {
                if (widget) widget->surface().draw_row(anchor, ImRect(ImVec2(r.x, r.y), ImVec2(r.right(), r.bottom())));
            };
            builder->set_widget_hooks(std::move(hooks));
        }
    }

    void submit_open(cb::Session& session, cb::CommandInvocation command, const std::string& id) {
        opening_instrument = command.origin == cb::CommandOrigin::ui ? id : std::string{};
        tab_request = command.instrument_open_choice.has_value();
        open_review = {};
        request = session.queue().submit(std::move(command)).share();
    }

    void refresh(AppSession& app) {
        if (!bound) return;
        const auto current = bound->frame_snapshot();
        if (frame == current) return;
        frame = current;
        if (from_file) {
            if (frame && frame->file.blueprint && document != frame->file.blueprint) {
                document = frame->file.blueprint;
                runtime->set_blueprint(document->resolved);
            }
        } else if (frame && frame->blueprint != document) select(app, frame->blueprint);
    }

    void select(AppSession& app, std::shared_ptr<const cb::PageBlueprint> open) {
        const bool new_open = !document || !open || document->document != open->document;
        document = open;
        if (!open) {
            runtime->clear_blueprint();
            has_blueprint = false;
            layout_locked = false;
            instrument_id.clear();
            saved_id.clear();
            panels = sources = 0;
            dirty = false;
            return;
        }
        if (app.activate_restored_document()) restore_loading = true;
        const auto& id = open->instrument;
        if (caliper_load::file && !id.empty() && (new_open || !has_blueprint || id != instrument_id))
            load_frame().begin(id);
        show(open->resolved, id.empty() ? std::nullopt : std::optional(id));
        dirty = open->dirty;
        saved_id = id;
    }

    // Open in browser: disabled, with the reason, while there is nothing
    // the browser's page can show.
    std::string browser_disabled() const {
        if (from_file) return "the browser shows the workspace's saved instruments";
        if (saved_id.empty()) return "save the instrument first";
        return {};
    }
    void open_browser() {
        if (!open_in_browser || !browser_disabled().empty()) return;
        browser_why = open_in_browser(saved_id);
        if (browser_why.empty()) browser_given = saved_id;
    }
    // The page of the link draws the open blueprint while the app window has it, thus also its unsaved changes.
    std::string browser_note() const {
        return dirty && !saved_id.empty() && browser_given == saved_id ? kBrowserNote : std::string();
    }

    void show(const cb::blueprint::Blueprint& blueprint, const std::optional<std::string>& open_id) {
        caliper_load::Span span{"viewer.show", open_id ? std::string_view(*open_id) : std::string_view{}};
        if (!has_blueprint || open_id.value_or("") != instrument_id) {
            if (has_blueprint) runtime->clear_blueprint();
            load.select(app ? app->workspace() : "", open_id.value_or(""));
        }
        live_sources = ProjectLoading::live_sources(blueprint);
        if (open_id && !tab_target.empty() && *open_id == tab_target) {
            // Instruments can use identical panel IDs for different data and GPU resources.
            // Drop the old view before a new panel can reuse its last complete frame.
            runtime->clear_blueprint();
            if (widget) widget->surface().close();
            if (builder) builder->set_build_mode(false);
            focused.clear();
            command_open = false;
            tab_target.clear();
        }
        runtime->set_blueprint(blueprint);
        has_blueprint = true;
        const auto& a = blueprint.instrument;
        instrument_id = open_id.value_or("");
        title = a.title && !a.title->empty() ? *a.title : open_id.value_or("Untitled");
        layout_locked = a.layout_locked.value_or(false);
        panels = blueprint.panels.size();
        sources = blueprint.sources.size();
    }

    // `tab_names_page`: the tab row has the open instrument's tab. `command_key`: the page bar's ⌘K Command was
    // clicked this frame.
    bool draw_bars(const char* renderer_name, JobsTray* tray, bool tab_names_page, bool* command_key) {
        caliper_ui::PageBarInput bar;
        bar.leading = {{"page:home", "Home"}};
        if (!tab_names_page) bar.title = has_blueprint ? title : project_name;
        if (command_open) {
            const float gap = ImGui::GetStyle().ItemSpacing.x;
            ImGui::PushFont(sternbild::fonts().mono, sternbild::font_size::mono);
            const float prompt_width = ImGui::CalcTextSize(kCommandPrompt).x + 2.0f * gap + 1.0f;
            ImGui::PopFont();
            bar.command_input = {prompt_width + kCommandWidth, [this](float room, bool) { draw_command_input(room); }};
        }
        if (builder && has_blueprint && !from_file)
            bar.group = {BuilderPane::compact_bar_width(), [this](float room, bool in_popup) { builder->page_bar(room, in_popup); }};
        if (run && has_blueprint && !from_file) {
            bar.actions.push_back(caliper_ui::run_action(run_again));
        } else if (const auto action = caliper_ui::stop_action(stop); action && has_blueprint && !from_file) {
            bar.actions.push_back(*action);
        }
        if (new_instrument && !from_file) bar.actions.push_back({"page:new-instrument", kNewInstrumentLabel, kNewInstrumentKey});
        if (open_in_browser && has_blueprint) {
            const std::string off = browser_disabled();
            bar.actions.push_back({"page:browser", kBrowserLabel, "",
                                   !off.empty() ? off : !browser_why.empty() ? browser_why : dirty ? kBrowserNote : "", off.empty()});
        }
        if (chat) bar.actions.push_back(chat->bar_action());
        bar.actions.push_back({"page:command", "Command", shortcuts::kKeyCommand.symbol});
        const caliper_ui::PageBarRequest request = caliper_ui::draw_page_bar(bar, items);
        if (request.group_hidden) builder->clear_page_bar_items();
        const bool home = request.action == "page:home";
        if (request.action == "page:run") {
            auto fn = run;
            fn();
        } else if (request.action == "page:stop") {
            stop_run();
        } else if (request.action == "page:new-instrument") {
            new_instrument();
        } else if (request.action == "page:browser") {
            open_browser();
        } else if (request.action == "page:chat") {
            chat->toggle();
        } else if (request.action == "page:command") {
            *command_key = true;
        }
        // The status bar: the machine, then the page's facts.
        using caliper_ui::StatusFact;
        std::vector<caliper_ui::StatusItem> status = ::host_status_items(renderer_name);
        for (auto& item : caliper_alive::host_alive_status_items(true)) status.push_back(std::move(item));
        caliper_ui::InstrumentFacts facts{workspace};
        if (has_blueprint) facts.shown = {panels, sources, layout_locked, dirty};
        caliper_ui::add_instrument_items(status, facts);
        if (has_blueprint) {
            if (building())
                if (auto refusal = builder->error_status_item()) status.push_back(std::move(*refusal));
            if (const std::string note = browser_note(); !note.empty()) status.push_back({StatusFact::browser, note});
        }
        if (!status_note.empty()) status.push_back({StatusFact::notice, status_title, status_note, "status:note"});
        sternbild::status_bar_begin();
        caliper_ui::draw_status_items(status, items);
        sternbild::status_bar_end();
        // The jobs tray's strip above the status bar while it is open (and
        // the approval cards' above it), then the side chat's column at the
        // right: the blueprint fills what they leave.
        if (tray) tray->draw();
        // In build mode the chat is the builder's right column's lower part,
        // drawn inside the page (ChatPane::draw_in()); otherwise its own column.
        if (chat && !building()) chat->draw_column();
        return home;
    }

    // The command input: the house's ruled line (the landing's), with the
    // bronze prompt mark before it. Typing focuses the first panel whose
    // title holds the words; Enter opens its prompt; Escape closes the line.
    bool command_entered = false;
    void draw_command_input(float room) {
        const float end = ImGui::GetCursorPosX() + room;
        ImGui::PushFont(sternbild::fonts().mono, sternbild::font_size::mono);
        ImGui::PushStyleColor(ImGuiCol_Text, sternbild::col::bronze);
        ImGui::TextUnformatted(kCommandPrompt);
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32_BLACK_TRANS);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32_BLACK_TRANS);
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32_BLACK_TRANS);
        ImGui::PushStyleColor(ImGuiCol_NavCursor, IM_COL32_BLACK_TRANS);   // the rule marks it
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
        ImGui::SetNextItemWidth(std::clamp(end - ImGui::GetCursorPosX(), 1.0f, kCommandWidth));
        char buf[256];
        std::snprintf(buf, sizeof buf, "%s", command.c_str());
        const bool entered = caliper_ui::ControlPress::item("page:command-input", "##blueprint.command", [&](auto id) {
            return ImGui::InputTextWithHint(id, "Panel", buf, sizeof buf, ImGuiInputTextFlags_EnterReturnsTrue);
        });
        sternbild::item_help(shortcuts::kFindKey);
        if (command_focus) {
            // The page bar is a menu bar, where keyboard focus does not go;
            // the input is activated instead, from the next frame.
            ImGui::ActivateItemByID(ImGui::GetItemID());
            command_focus = false;
        }
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        items["page:command-input"] = ImRect(a, b);
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(a.x, b.y - 1.0f), b,
                                                  ImGui::IsItemActive() ? sternbild::accent().focus
                                                                        : sternbild::col::rule);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(4);
        if (command != buf) {
            command = buf;
            const std::string found = find_panel(command);
            if (!found.empty()) focused = found;
        }
        if (entered) command_entered = true;
    }

    // The blueprint over the work area the strips leave this frame.
    void draw_no_instruments(const ImRect& area) {
        const char* sentence = "This project has no instruments.";
        ImGui::PushFont(sternbild::fonts().ui, sternbild::font_size::ui);
        const ImVec2 text = ImGui::CalcTextSize(sentence);
        const ImVec2 button = sternbild::solid_button_size(kNewInstrumentLabel);
        const float block_h = text.y + sternbild::metric::gap + button.y;
        const float top = std::floor(area.Min.y + std::max(0.0f, (area.GetHeight() - block_h) * 0.5f));
        ImGui::SetCursorScreenPos(ImVec2(std::floor(area.Min.x + (area.GetWidth() - text.x) * 0.5f), top));
        ImGui::PushStyleColor(ImGuiCol_Text, sternbild::col::secondary);
        ImGui::TextUnformatted(sentence);
        ImGui::PopStyleColor();
        ImGui::SetCursorScreenPos(ImVec2(std::floor(area.Min.x + (area.GetWidth() - button.x) * 0.5f),
                                         top + text.y + sternbild::metric::gap));
        if (caliper_ui::pressed("empty:new-instrument", sternbild::solid_button(kNewInstrumentLabel))) new_instrument();
        sternbild::item_help(kNewInstrumentKey);
        items["empty:new-instrument"] = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        ImGui::PopFont();
    }

    PageCapture* capture = nullptr;

    void draw_blueprint() {
        ImRect area = work_area();
        launch_overlay_area = area;
        if (area.GetWidth() < 1.0f || area.GetHeight() < 1.0f) return;
        ImGui::SetNextWindowPos(area.Min);
        ImGui::SetNextWindowSize(area.GetSize());
        ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
                                       ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
                                       ImGuiWindowFlags_NoScrollWithMouse;
        const bool open = ImGui::Begin("##caliper_blueprint_page", nullptr, flags);
        ImGui::PopStyleVar(3);
        auto cover_project = [&] {
            auto surface = load.report({caliper::LoadStageId::open, "Opening the project"}, {});
            surface.title = project_name.empty() ? "Project" : project_name;
            load.cover(area, surface);
        };
        if (open && !from_file && app && (app->opening() || app->restored_document())) {
            cover_project();
            ImGui::End();
            return;
        }
        // A project with no instrument: one sentence and one action, New
        // Instrument (VS Code opens an empty folder with its start actions,
        // JetBrains an empty project with no editor). Until the page has read
        // a new instrument, it keeps this last complete frame, and it changes
        // to the instrument in one step, never through a blank frame.
        if (open && !from_file && !has_blueprint && no_instruments && new_instrument) {
            draw_no_instruments(area);
            ImGui::End();
            return;
        }
        if (open) {
            const BlueprintLook look = house_blueprint_look();
            cb::Session* ses = app ? app->session() : nullptr;
            // The frame snapshot that the session published after the drain of this frame. A blueprint
            // from a file is not the instrument that the session shows.
            const auto snapshot = from_file ? nullptr : frame;
            const auto* page = from_file && frame ? frame->file.frame.get() : snapshot ? snapshot->page.get() : nullptr;
            const std::optional<cb::RunState> no_run;
            LoadingRun loading_run(page ? page->run_state : no_run, page ? page->load_state : std::string());
            if (from_file && frame) runtime->set_frame_snapshot(frame->file.blueprint, frame->file.frame);
            else if (snapshot && building()) runtime->set_frame_snapshot(snapshot->editor.blueprint, snapshot->editor.page);
            else runtime->set_frame_snapshot(snapshot ? snapshot->blueprint : nullptr, snapshot ? snapshot->page : nullptr);
            if (frame) runtime->frame_includes(frame->completed);
            // The Builder drew a draft. The page draws the displayed instrument again.
            const bool draft_page = snapshot && building() && snapshot->editor.blueprint != snapshot->blueprint;
            if (drew_draft && !draft_page && snapshot && snapshot->blueprint) runtime->set_blueprint(snapshot->blueprint->resolved);
            drew_draft = draft_page;
            // Each page has its own evaluations, thus the runtime gets those of the blueprint that it draws.
            runtime->set_evaluations(!snapshot ? nullptr : building() ? snapshot->editor.evaluations : snapshot->graph->evaluations,
                [ses](cb::EvaluationChange change) {
                    ses->queue().post_reply([ses, change = std::move(change)]() mutable {
                        change.apply(ses->history());
                    });
                });
            runtime->set_stroke_inputs(snapshot && !draft_page ? snapshot->stroke_inputs : nullptr);
            pad_instrument = snapshot && !draft_page && snapshot->blueprint ? snapshot->blueprint->instrument : std::string();
            // The page routes ⌘K and Escape (blueprint_key_action); the surface
            // takes Enter on its card and polls its agent.
            const bool recovering = restore_loading && !building();
            const auto* readout = live_sources && !building() && ses ? LoadingRun::readout() : nullptr;
            const auto* guide = from_file ? selected_guide({}, blueprint_file) : selected_guide(instrument_id);
            if (!from_file && load.replacing_run(readout)) {
                // The runtime still owns the previous run's panels and controls until the stream changes.
                run_status.reset();
                load.strip(area, nullptr, readout);
                launch_overlay_area = area;
                const auto wait = load.report({caliper::LoadStageId::python, "Waiting for the new run to connect"},
                                              {});
                load.cover(area, wait, guide);
                ImGui::End();
                return;
            }
            if (!live_sources || building() || !page) run_status.reset();
            else {
                const std::string& state = ProjectLoading::shown_state(readout, page->load_state);
                const bool from_readout = &state != &page->load_state;
                const bool attached = page->run_state && page->run_state->attached;
                // Each client can capture the panels, thus they show only the reason that each reader may have.
                const auto shared = load.run_status(state, attached, page->load_reason);
                if (shared && load.run_failed()) loading_run.show_instead(*shared);
                run_status = load.run_status(state, attached, from_readout ? LoadingRun::failure() : page->load_reason);
            }
            InstrumentWindow window;
            window.readout = readout;
            window.guide = guide;
            window.building = building();
            window.finish = [&](bool complete) { load.finish(complete); };
            window.content = [&](const ImRect& area, const ViewLoading& loading) {
                launch_overlay_area = area;
                ImGui::BeginDisabled(recovering);
                if (ses && !from_file) note_piece_commands(*ses, true);
                note_control_commands(from_file ? nullptr : ses);
                if (widget) widget->frame(look, focused, /*keys=*/false);
                if (building()) {
                    // The builder's regions; it draws the runtime on its canvas,
                    // takes the page's focus when the page changed it and gives
                    // its own back.
                    builder->set_chat(chat && chat->open(), [this](const BlueprintRect& r) {
                        if (chat) chat->draw_in(r.x, r.y, r.w, r.h);
                    });
                    builder->draw(area, *runtime, look, &focused, capture);
                } else {
                    runtime->set_empty_hint({});
                    const auto draw_start = caliper_load::file ? load_frame().draw_start() : 0;
                    {
                        PageCapture::Scope content(capture);
                        runtime->draw(area, look);
                    }
                    if (draw_start) load_frame().drew(draw_start);
                    focus_and_frame();
                }
                ImGui::EndDisabled();
                if (caliper_load::file) load_frame().gate(loading.gate() != nullptr, loading.has_status(), ImGui::GetFrameCount());
                if (recovering && !loading.gate()) restore_loading = false;
            };
            const LoadFacts facts{page != nullptr, page ? page->load_shaders : std::nullopt};
            const auto draw = draw_instrument(*runtime, load, area, look, run_status, facts, false, window);
            if (ses) {
                // A private preview can have local writes. The published page sends its
                // state, pick and cursor commands through the same outbox as the controls.
                runtime->flush_ui_state_writes();
                send_control_commands(*ses);
                if (!from_file) {
                    for (auto& uc : runtime->take_ui_commands()) {
                        cb::CommandInvocation inv;
                        inv.name = std::move(uc.command.name);
                        inv.args = std::move(uc.command.args);
                        inv.buffers = std::move(uc.command.buffers);
                        inv.origin = cb::CommandOrigin::agent;
                        inv.client = "piece";
                        inv.source_panel = uc.panel_id;
                        PieceCommand pending;
                        pending.receipt = std::move(uc.receipt);
                        pending.panel = uc.panel_id;
                        pending.name = inv.name;
                        pending.generation = runtime->blueprint_generation();
                        if (const auto& bp = runtime->blueprint();
                            bp && !bp->evaluation_owner.empty() && !uc.command.evaluation_id.empty()) {
                            inv.evaluation_owner = bp->evaluation_owner;
                            inv.evaluation_id = std::move(uc.command.evaluation_id);
                            inv.parent_evaluation = std::move(uc.command.parent_evaluation);
                            inv.evaluation_run = std::move(uc.command.evaluation_run);
                            if (page) inv.evaluation_attachment = page->run_attachment;
                            const auto key = inv.args.find("key");
                            const auto reply = inv.args.find("reply");
                            const std::string_view logical = key != inv.args.end() && key->is_string()
                                ? std::string_view(key->get_ref<const std::string&>()) : std::string_view{};
                            pending.evaluation_lane = cb::evaluation_lane(inv.evaluation_owner, logical,
                                                                         reply != inv.args.end() && *reply == "scores");
                            pending.poll.name = inv.name;
                            pending.poll.origin = inv.origin;
                            pending.poll.client = inv.client;
                            pending.poll.source_panel = inv.source_panel;
                            pending.poll.evaluation_owner = inv.evaluation_owner;
                            pending.poll.evaluation_run = inv.evaluation_run;
                            pending.poll.evaluation_attachment = inv.evaluation_attachment;
                            // A linked flight keeps its own terminal writer until it drains or retires.
                            piece_commands.erase(std::remove_if(piece_commands.begin(), piece_commands.end(),
                                [&](const PieceCommand& old) {
                                    return !old.receipt && old.evaluation_lane == pending.evaluation_lane;
                                }),
                                piece_commands.end());
                        }
                        auto* pen = runtime->stroke_controller();
                        pending.combined = pending.receipt && pen && pen->bindings.combined;
                        std::shared_ptr<cb::EvaluationWatch> watch;
                        if (pending.combined) {
                            pending.poll.evaluation_id = inv.evaluation_id;
                            if (stroke::Controller::command_state(*runtime, pending.poll, pending.receipt,
                                    pending.generation) != stroke::CommandState::current) continue;
                            auto* sources = &ses->data_sources();
                            auto route = cb::evaluation_route(sources, pending.evaluation_lane);
                            if (route.supported && route.available) {
                                watch = cb::watch_evaluation(sources, inv);
                                if (!watch) {
                                    // A lost slot or refusal can clear before this recheck.
                                    // Never block on a replacement that is already usable.
                                    const auto current = cb::evaluation_route(sources, pending.evaluation_lane);
                                    if (!current.available) route = current;
                                }
                            }
                            if (!watch) {
                                pen->deferred(route);
                                continue;
                            }
                        }
                        pending.result = ses->queue().submit(std::move(inv));
                        if (watch) {
                            // CommandQueue returns immediate refusal before enqueue.
                            // A later refusal to poll must leave this same watch intact.
                            if (pending.result.wait_for(std::chrono::seconds(0)) == std::future_status::ready &&
                                pending.result.get().error.code == caliper_codes::kCommandQueueFull) {
                                watch->retire();
                                pen->deferred(std::nullopt);
                                continue;
                            }
                            pen->admitted(std::move(watch));
                        }
                        piece_commands.push_back(std::move(pending));
                    }
                    note_piece_commands(*ses);
                    if (const auto* pen = runtime->stroke_controller(); pen && pen->bindings.combined && snapshot && snapshot->page && !drew_draft) {
                        const auto& panel = pen->bindings.pad;
                        const auto saved = snapshot->page->notices.find(panel);
                        const bool shown = saved != snapshot->page->notices.end() && saved->second.command == "run.eval";
                        if (shown ? saved->second.error.message != pen->problem() : !pen->problem().empty())
                            ses->note_page_command(panel, "run.eval", pen->notice());
                    }
                    for (auto& fa : runtime->take_foreign_piece_approvals()) {
                        ses->submit_approve_foreign_piece(fa.target, fa.sha256);
                    }
                } else {
                    (void)runtime->take_ui_commands();
                    (void)runtime->take_foreign_piece_approvals();
                }
            }
            // Graph skips runtime.draw(). Its retained layout belongs to the old canvas.
            if (!building() || !builder->graph_mode()) remember_canvas_items(draw);
            if (draw != InstrumentDraw::instrument) {
                ImGui::End();
                return;
            }
            restore_loading = false;
            panel_menu();
            take_remove();
        }
        ImGui::End();
    }

    void remember_canvas_items(InstrumentDraw draw) {
        for (const auto& lp : runtime->layout().panels) {
            // A capture includes the canvas even when the page cover hides it.
            const auto uo = runtime->ui_panel_output(lp.id);
            if (uo && uo->input_changed) changed_inputs.push_back(lp.id);
            if (draw != InstrumentDraw::instrument) {
                // Only the foreground Stop or Restart control takes input through the cover.
                if (!uo || (!uo->running && !uo->stopped) || uo->widgets.empty()) continue;
                const auto& control = uo->widgets.back();
                const auto& r = control.rect;
                items["ui:" + lp.id + ":" + control.label] =
                    ImRect(ImVec2(r[0], r[1]), ImVec2(r[0] + r[2], r[1] + r[3]));
                continue;
            }
            items["panel:" + lp.id] = ImRect(ImVec2(lp.rect.x, lp.rect.y), ImVec2(lp.rect.right(), lp.rect.bottom()));
            if (uo) {
                for (const auto& w : uo->widgets) {
                    if (!w.label.empty()) {
                        const ImRect wr(ImVec2(w.rect[0], w.rect[1]),
                                        ImVec2(w.rect[0] + w.rect[2], w.rect[1] + w.rect[3]));
                        items["ui:" + lp.id + ":" + w.label] = wr;
                        std::string slug = w.label.substr(0, w.label.find("##"));
                        for (char& ch : slug) {
                            if (ch == ' ' || ch == '\t') ch = '_';
                        }
                        if (!slug.empty() && slug != w.label) items["ui:" + lp.id + ":" + slug] = wr;
                    }
                }
                if (uo->error.code == caliper_codes::kProgramNeedsReview) {
                    for (const auto& w : uo->widgets) {
                        if (w.label == "Approve piece") {
                            items["foreign_approve:" + lp.id] =
                                ImRect(ImVec2(w.rect[0], w.rect[1]), ImVec2(w.rect[0] + w.rect[2], w.rect[1] + w.rect[3]));
                        }
                    }
                }
            }
        }
        if (draw != InstrumentDraw::instrument) return;
        const auto& bp_shown = runtime->blueprint();
        for (const auto& [panel_id, rect] : runtime->foreign_approve_rects()) {
            items["foreign_approve:" + panel_id] = rect;
            if (bp_shown) {
                for (const cb::blueprint::Program& p : bp_shown->programs) {
                    if (p.panel.value_or("") == panel_id && !p.id.empty() && p.id != panel_id) {
                        items["foreign_approve:" + p.id] = rect;
                    }
                }
            }
        }
    }

    // The runtime's overlay, inside each panel's own window after its
    // content: the bronze frame of the focused panel, which the panel's
    // content would otherwise cover, the app's panel overlay (the approval
    // cards' mark), then the inline surface.
    void install_overlay() {
        runtime->set_header_right([this](const BlueprintPanelFrame& f) {
            if (!f.preview && can_remove(f.id)) return remove_bounds(f, house_blueprint_look()).Min.x;
            return f.header.Max.x;
        });
        runtime->set_overlay([this](const BlueprintPanelFrame& f) {
            PageCapture::Scope overlay(capture, false);
            if (f.id == focused)
                ImGui::GetWindowDrawList()->AddRect(f.rect.Min, f.rect.Max, sternbild::col::bronze, 0.0f, 0, 1.0f);
            if (panel_overlay) {
                const PreparedPanel* p = runtime->prepared(f.id);
                panel_overlay(f.id, p ? p->title : std::string(), f.rect.Min.x, f.rect.Min.y, f.rect.GetWidth(),
                              f.rect.GetHeight(), f.header.GetHeight());
            }
            remove_control(f);
            if (widget) widget->overlay(f);
        });
    }

    // A click inside a shown panel focuses it, and the focused panel gets a
    // bronze frame, the palette's colour for focus, drawn by the overlay
    // above. A panel that is no longer shown loses the focus.
    void focus_and_frame() {
        const BlueprintLayout& layout = runtime->layout();
        const bool clicked = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
            (ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
             (ImGui::GetIO().MouseClicked[ImGuiMouseButton_Left] && caliper_ui::UiPieceInput::owns_body_button_in(
                 *ImGui::GetCurrentContext(), ImGuiMouseButton_Left, *ImGui::GetCurrentWindowRead())));
        const ImVec2 mouse = ImGui::GetMousePos();
        bool still_shown = false;
        for (const auto& lp : layout.panels) {
            const ImRect r(ImVec2(lp.rect.x, lp.rect.y), ImVec2(lp.rect.right(), lp.rect.bottom()));
            if ((clicked && r.Contains(mouse)) ||
                caliper_ui::ControlPress::take("panel:" + lp.id, !runtime->page_covered())) focused = lp.id;
            if (lp.id == focused) still_shown = true;
        }
        if (!still_shown) focused.clear();
    }
};

BlueprintPage::BlueprintPage(bool live_pieces) : impl_(std::make_unique<Impl>(live_pieces)) {
    impl_->install_overlay();
}

BlueprintPage::~BlueprintPage() { impl_->unbind_renderers(); }

bool BlueprintPage::built() { return true; }

void BlueprintPage::draw_opening(bool project, bool instrument, std::string_view instrument_id) {
    if (!project && !instrument && impl_->opening_instrument.empty()) {
        impl_->opening_progress.reset();
        return;
    }
    if (!impl_->opening_progress) impl_->opening_progress.emplace();
    auto surface = impl_->opening_progress->report({caliper::LoadStageId::open,
        project ? "Opening the project" : "Opening the instrument"});
    if (project) surface.title = impl_->project_name.empty() ? "Project" : impl_->project_name;
    if (instrument_id.empty()) instrument_id = impl_->opening_instrument;
    const auto* guide = project ? nullptr : selected_guide(instrument_id);
    ImRect area = work_area();
    if (area.GetWidth() < 1.0f || area.GetHeight() < 1.0f) return;
    ImGui::SetNextWindowPos(area.Min);
    ImGui::SetNextWindowSize(area.GetSize());
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    if (ImGui::Begin("##opening-document", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                    ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing |
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        if (!project) {
            const auto& status = impl_->run_status;
            impl_->load.strip(area, status ? &*status : nullptr, LoadingRun::readout());
        }
        impl_->load.cover(area, surface, guide);
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

bool BlueprintPage::take_open(const AppSession& session) {
    if (impl_->tab_navigation.valid()) {
        if (impl_->tab_navigation.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
        // A successful tab open has exactly one journal entry. Home consumes just that entry.
        if (!impl_->tab_choice && impl_->tab_navigation.get().ok) ++impl_->opens_taken;
        impl_->tab_navigation = {};
        impl_->tab_choice.reset();
    }
    const uint64_t n = session.blueprints_opened();
    if (n == impl_->opens_taken) return false;
    const uint64_t a = session.agent_blueprints_opened();
    impl_->opened_by_agent = a - impl_->agent_opens_taken >= n - impl_->opens_taken;
    impl_->opens_taken = n;
    impl_->agent_opens_taken = a;
    return true;
}

bool BlueprintPage::opened_by_agent() const { return impl_->opened_by_agent; }

BlueprintPage::OpenReview BlueprintPage::open_review(AppSession& session, const caliper_api::CommandSource& source) {
    cb::Session* s = session.session();
    if (!s) return OpenReview::opens;
    const auto inv = instrument_command("instrument.open", {}, source);
    if (!s->review().on(inv.origin)) return OpenReview::opens;
    const std::optional<cb::OpenBlueprint> open = s->open_blueprint();
    return open && open->dirty ? OpenReview::waits : OpenReview::opens;
}

bool BlueprintPage::request_open(AppSession& session, const std::string& id, const caliper_api::CommandSource& source) {
    cb::Session* s = session.session();
    if (!s) return false;
    impl_->app = &session;
    impl_->submit_open(*s, instrument_command("instrument.open", id, source), id);
    impl_->request_error.clear();
    return true;
}

bool BlueprintPage::request_new(AppSession& session, const std::string& title) {
    cb::Session* s = session.session();
    if (!s) return false;
    cb::CommandInvocation inv;
    inv.name = "blueprint.new";
    inv.args = title.empty() ? nlohmann::json::object() : nlohmann::json{{"title", title}};
    inv.origin = cb::CommandOrigin::ui;
    impl_->new_review = {};
    impl_->request_new_f = s->queue().submit(std::move(inv)).share();
    impl_->request_error.clear();
    return true;
}

bool BlueprintPage::take_new() {
    const bool r = impl_->new_done;
    impl_->new_done = false;
    return r;
}

bool BlueprintPage::has_open_blueprint(AppSession& session) {
    cb::Session* s = session.session();
    return s && s->page_blueprint();
}

std::string BlueprintPage::open_title(AppSession& session) {
    cb::Session* s = session.session();
    const auto open = s ? s->page_blueprint() : nullptr;
    if (!open) return {};
    const auto& a = open->resolved.instrument;
    if (a.title && !a.title->empty()) return *a.title;
    return open->instrument.empty() ? "Untitled" : open->instrument;
}

bool BlueprintPage::has_unsaved_blueprint(AppSession& session) {
    cb::Session* s = session.session();
    const auto open = s ? s->page_blueprint() : nullptr;
    return open && open->dirty;
}

bool BlueprintPage::importing() const { return impl_->builder && impl_->builder->importing(); }

bool BlueprintPage::request_answered(std::string* error, bool* was_new) {
    Impl& im = *impl_;
    for (const bool is_new : {true, false}) {
        auto& f = is_new ? im.request_new_f : im.request;
        if (!f.valid() || f.wait_for(std::chrono::seconds(0)) != std::future_status::ready) continue;
        auto r = f.get();
        if (!r.approval.empty() && im.app && im.app->session()) {
            // Consume the end after the drain stores its response.
            auto& review = is_new ? im.new_review : im.open_review;
            if (review.id.empty()) review.id = r.approval;
            auto answer = im.app->session()->follow_approval(review.id, review.cursor);
            if (!answer) continue;
            r = std::move(*answer);
            review.id = r.approval;
            if (!review.id.empty()) continue;
        }
        f = {};
        const bool left_tab = !is_new && im.tab_request && !im.tab_choice;
        if (!is_new) {
            im.opening_instrument.clear();
            im.tab_request = false;
            if (!r.ok) im.tab_target.clear();
        }
        if (is_new && r.ok) im.new_done = true;
        if (error) *error = r.ok || left_tab ? std::string() : r.error.code + ": " + r.error.message;
        if (was_new) *was_new = is_new;
        return true;
    }
    return false;
}

void BlueprintPage::enter(AppSession& session) {
    impl_->from_file.reset();
    impl_->bind(session);
    impl_->frame = impl_->bound ? impl_->bound->frame_snapshot() : nullptr;
    impl_->select(session, impl_->bound ? impl_->bound->page_blueprint() : nullptr);
}

bool BlueprintPage::enter_file(AppSession& session, const std::string& blueprint_path, std::string* error) {
    BlueprintFile file = read_blueprint_file(blueprint_path);
    if (!file.ok) {
        if (error) *error = file.reason;
        return false;
    }
    Impl& im = *impl_;
    im.bind(session);
    im.from_file = std::make_shared<const cb::blueprint::Blueprint>(std::move(file.blueprint));
    if (im.bound) im.bound->show_window_file(im.from_file);
    im.frame.reset();
    im.document.reset();
    im.restore_loading = false;
    im.dirty = false;
    im.show(*im.from_file, std::nullopt);
    im.blueprint_file = blueprint_path;
    im.load.select({}, blueprint_path);
    return true;
}

BlueprintPage::Result BlueprintPage::draw(AppSession& session, const char* renderer_name, JobsTray* tray, bool escape,
                                          SavePrompt* prompt, bool popup_open_prev, PageCapture* capture,
                                          bool chromeless) {
    const bool popup_at_start = popup_open_prev || any_popup_open();
    Impl& im = *impl_;
    im.bind(session);
    im.deliver_draft();
    im.apply_pending_ollama(session);
    im.refresh(session);
    Result r;
    bool clicked_command = false;
    // The hidden driver must not see an old popup, bar or skipped pane.
    im.layout_settled = false;
    im.items.clear();
    im.changed_inputs.clear();
    if (im.builder) im.builder->clear_item_rects();
    const bool tab_names_page =
        prompt && !im.from_file && im.has_blueprint && prompt->instruments.tabs.has(im.instrument_id);
    if (!chromeless) r.home = im.draw_bars(renderer_name, tray, tab_names_page, &clicked_command);
    im.clicked_tab.clear();
    im.no_instruments = prompt && prompt->instruments.tabs.empty();
    if (prompt && !im.from_file) {
        const caliper_ui::TabRowRequest tabs =
            prompt->instruments.tabs.draw(im.instrument_id, tabs_busy(*prompt), im.items, (bool)im.new_instrument);
        im.clicked_tab = tabs.open;
        // A tab menu's file action goes through the same actions, dialogs and
        // confirmations as the start screen's Inspector had them.
        if (tabs.action) prompt->instruments.act(*tabs.action, tabs.action_id, *prompt);
        if (tabs.new_instrument && im.new_instrument) im.new_instrument();
    }
    auto& display = *ImGui::GetCurrentContext();
    if (im.widget_open() || im.command_open || ImGui::GetIO().WantTextInput ||
        (prompt && prompt->waiting()) || clicked_command)
        caliper_ui::UiPieceInput::reserve_escape(display);
    if (capture) capture->replays = caliper_ui::UiPieceReplay::capture_draw_lists();
    im.capture = capture;
    im.draw_blueprint();
    im.capture = nullptr;
    if (caliper_ui::UiPieceInput::pen_cancelled(display)) escape = false;
    im.apply_pending_ollama(session);
    const bool popup_takes_keys = popup_at_start || any_popup_open();
    if (*kNewInstrumentKey && !popup_takes_keys && im.new_instrument && !im.from_file &&
        !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F3, false))
        im.new_instrument();
    // ⌘K and Escape (blueprint_key_action). ImGuiMod_Ctrl is the Command key on
    // macOS, as on the landing screen; the page bar's ⌘K Command is the same
    // key. An open inline prompt, and then the page's command input, take
    // Escape first, also while their input has the keyboard. Then the page
    // clears the panel selection or focus.
    const bool command_key = clicked_command ||
        (!popup_takes_keys && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_K));
    if (!im.widget_open() && !popup_takes_keys &&
        ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_F)) {
        im.command_open = true;
        im.command_focus = true;
    }
    escape = escape && !popup_takes_keys;
    const bool esc_key = !popup_takes_keys && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (im.widget_open() && esc_key) {
        im.widget->surface().escape();
        escape = false;
    } else if (im.command_open && esc_key) {
        im.command_open = false;
        im.command.clear();
        escape = false;
    } else if (escape && !im.runtime->selection().empty()) {
        im.runtime->clear_selection();   // the selection goes before the focus
        escape = false;
    }
    // The builder handles editing keys and takes Escape before the page.
    if (im.builder && im.has_blueprint && !im.from_file && !im.widget_open() && im.builder->keys(escape)) escape = false;
    caliper_alive::set_host_build_mode(im.building());
    if (!im.building()) {
        const ImRect overlay_area =
            (im.launch_overlay_area.GetWidth() > 0.0f && im.launch_overlay_area.GetHeight() > 0.0f)
                ? im.launch_overlay_area
                : work_area();
        caliper_alive::draw_host_launch_log_overlay(overlay_area, &im.items);
    }
    // ⌫ or Delete on the focused panel of the instrument page (in build mode
    // the pane's keys take it), unless a text field, the command input or
    // the inline prompt has the keyboard.
    if (!im.building() && !im.focused.empty() && !im.command_open && !ImGui::GetIO().WantTextInput &&
        (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) &&
        im.can_remove(im.focused)) {
        im.remove_request = im.focused;
        im.take_remove();
    }
    if (im.command_entered) {
        // Enter on the command input: the found panel's inline prompt.
        im.command_entered = false;
        im.command_open = false;
        im.command.clear();
        if (!im.focused.empty()) im.open_widget(session, im.focused);
    }
    switch (blueprint_key_action(command_key, escape, !im.focused.empty())) {
        case BlueprintKeyAction::panel_prompt:
            im.command_open = false;
            im.open_widget(session, im.focused);
            break;
        case BlueprintKeyAction::page_command:
            if (im.building() && im.builder->open_file_prompt()) {
                // ⌘K on the row of a file just dropped, selected in Sources.
            } else {
                im.command_open = true;
                im.command_focus = true;
            }
            break;
        case BlueprintKeyAction::unfocus:
            im.focused.clear();
            break;
        case BlueprintKeyAction::none:
            break;
    }
    // A document request replaces the canvas. A file dialog consumes its
    // answer after this draw, too late for ImGui to hover the page beneath it.
    im.layout_settled = !im.request.valid() && !im.request_new_f.valid() && !im.tab_navigation.valid() &&
                        (!prompt || !prompt->instruments.awaiting_result()) && (!tray || !tray->layout_pending());
    return r;
}

bool BlueprintPage::build_mode() const { return impl_->building(); }
bool BlueprintPage::draws_panels() const { return !impl_->from_file && !(impl_->building() && impl_->builder->graph_mode()); }

void BlueprintPage::set_build_mode(bool on) {
    if (impl_->builder && !impl_->from_file) impl_->builder->set_build_mode(on);
}

bool BlueprintPage::drop_files(AppSession& session, const std::vector<std::string>& paths, std::string* why) {
    Impl& im = *impl_;
    im.bind(session);
    if (!im.builder || im.from_file || !im.has_blueprint) {
        if (why) *why = "no open blueprint is shown";
        return false;
    }
    im.builder->set_build_mode(true);
    if (!im.builder->drop_files(paths)) {
        if (why) *why = im.builder->error().message;
        return false;
    }
    return true;
}

BuilderPane* BlueprintPage::builder() { return impl_->builder.get(); }

void BlueprintPage::set_hidden(bool hidden) { impl_->hidden = hidden; }

void BlueprintPage::set_api_files(ApiFiles files) { impl_->api_files = std::move(files); }

void BlueprintPage::set_chat(ChatPane* chat) { impl_->chat = chat; }

void BlueprintPage::set_agent_settings(AgentSettings* settings) {
    Impl& im = *impl_;
    if (im.settings) im.settings->set_on_change(nullptr);
    im.settings = settings;
    if (settings) settings->set_on_change([&im] { im.retire_widget(); });
}

void BlueprintPage::set_save_copy(std::function<bool(const std::string&, std::function<void()>)> offer) {
    impl_->save_copy = std::move(offer);
    if (impl_->builder) impl_->builder->set_save_copy(impl_->save_copy);
}

void BlueprintPage::set_open_in_browser(std::function<std::string(const std::string&)> open) {
    impl_->open_in_browser = std::move(open);
}

void BlueprintPage::set_new_instrument(std::function<void()> make) { impl_->new_instrument = std::move(make); }

void BlueprintPage::set_run_control(std::function<void()> run, bool again) {
    impl_->run = std::move(run);
    impl_->run_again = again;
}

void BlueprintPage::set_run_stop(cb::PageStop stop, std::function<void()> press) {
    impl_->stop = std::move(stop);
    impl_->stop_run = std::move(press);
}

void BlueprintPage::set_project_name(std::string name) { impl_->project_name = std::move(name); }

void BlueprintPage::set_dim_names(std::function<std::vector<std::string>(const std::string&)> names) {
    impl_->dim_names = std::move(names);
}

void BlueprintPage::set_live_core(std::function<CaliperCore*()> core) { impl_->runtime->set_live_core(std::move(core)); }

void BlueprintPage::set_script_statuses(std::function<std::vector<caliper_builder::ProgramStatus>()> statuses) {
    impl_->runtime->set_script_statuses(std::move(statuses));
}

bool BlueprintPage::pick_scene(const std::string& panel_id, float u, float v) {
    return impl_->runtime->pick_scene(panel_id, u, v);
}

bool BlueprintPage::scene_ready(const std::string& panel_id) {
    const caliper_live_views::SceneView* v = impl_->runtime->scene_view_of(panel_id);
    return v && v->generation() > 0;
}

bool BlueprintPage::scene_probe(const std::string& panel_id, ScenePanelProbe* probe) {
    const caliper_live_views::SceneView* v = impl_->runtime->scene_view_of(panel_id);
    if (!v || v->generation() == 0 || !impl_->runtime->scene_rect(panel_id, probe->rect)) return false;
    impl_->runtime->scene_gesture(panel_id, &probe->down, &probe->pick_pending);
    probe->scene_frames = v->cost().frames;
    probe->program_frames = v->program_frames();
    probe->step = v->program_step();
    probe->camera = v->camera_text();
    probe->drawn = v->drawn_camera_text();
    return true;
}

std::string BlueprintPage::scene_panel_at(float x, float y) const { return impl_->runtime->scene_panel_at(x, y); }

const BlueprintRuntime* BlueprintPage::stroke_runtime() const { return impl_->runtime.get(); }

std::optional<cb::PageInk> BlueprintPage::page_ink() const {
    const auto* pen = draws_panels() && impl_->runtime ? std::as_const(*impl_->runtime).stroke_controller() : nullptr;
    if (!pen || !pen->bindings.pages || impl_->pad_instrument.empty()) return std::nullopt;
    auto ink = pen->page_ink();
    ink.instrument = impl_->pad_instrument;
    return ink;
}

bool BlueprintPage::audio_playing() const { return impl_->runtime && impl_->runtime->audio_playing(); }

const std::vector<std::string>& BlueprintPage::changed_ui_inputs() const { return impl_->changed_inputs; }

std::string BlueprintPage::source_frame_json() const {
    nlohmann::json out = nlohmann::json::object();
    const auto& blueprint = impl_->runtime->blueprint();
    if (blueprint) {
        for (const auto& panel : blueprint->panels) {
            const auto frame = impl_->runtime->ui_panel_output(panel.id);
            if (!frame) continue;
            auto& value = out[panel.id];
            value["shown_step"] = frame->shown_step ? nlohmann::json(*frame->shown_step) : nlohmann::json();
            value["loading"] = frame->loading;
            value["empty"] = frame->empty_state;
            value["partial"] = frame->partial_frame;
            value["held"] = frame->kept_last_good_frame;
            value["marked_other_step"] = frame->marked_other_step;
            value["error_card"] = frame->error_card;
            for (const auto& widget : frame->widgets) {
                if (widget.kind != "scene") continue;
                if (const auto* scene = impl_->runtime->ui_viewport_scene(panel.id, widget.label))
                    value["scene_steps"][widget.label] = scene->program_step();
            }
            if (!impl_->from_file && impl_->frame && impl_->frame->page) {
                const auto& cursor = impl_->frame->page->cursor;
                value["cursor_step"] = cursor.step;
                value["cursor_live"] = cursor.live;
            }
        }
    }
    return out.dump();
}

std::string BlueprintPage::browser_note() const { return impl_->browser_note(); }

void BlueprintPage::set_status_note(const std::string& note, const std::string& title) {
    impl_->status_title = title;
    impl_->status_note = note;
    impl_->load.set_notice(title, note);   // the page notice in the panels' place, as for a run that is not there
}

bool BlueprintPage::layout_settled(const SavePrompt* prompt) const {
    // The host can refresh the catalog between draws. Files outside the workspace have no tab strip.
    return impl_->layout_settled && (impl_->from_file || !prompt || !prompt->instruments.tabs.layout_pending());
}

bool BlueprintPage::item_rect(const std::string& name, float rect[4]) const {
    const Impl& im = *impl_;
    const auto it = im.items.find(name);
    if (it == im.items.end()) return false;
    rect[0] = it->second.Min.x, rect[1] = it->second.Min.y;
    rect[2] = it->second.GetWidth(), rect[3] = it->second.GetHeight();
    return true;
}

bool BlueprintPage::widget_action(const std::string& label) {
    if (!impl_->widget) return false;
    WidgetSurface& s = impl_->widget->surface();
    std::vector<WidgetAction> offered = s.row_actions();
    for (WidgetAction a : s.card_actions()) offered.push_back(a);
    for (WidgetAction a : offered) {
        if (label != widget_action_label(a)) continue;
        s.act(a);
        return true;
    }
    return false;
}

bool BlueprintPage::panel_rect(const std::string& panel_id, float rect[4]) const {
    for (const auto& lp : impl_->runtime->layout().panels)
        if (lp.id == panel_id) {
            rect[0] = lp.rect.x;
            rect[1] = lp.rect.y;
            rect[2] = lp.rect.w;
            rect[3] = lp.rect.h;
            return true;
        }
    return false;
}

std::string BlueprintPage::widget_state() const {
    return impl_->widget ? widget_state_name(impl_->widget->surface().state()) : "idle";
}

std::string BlueprintPage::widget_facts() const {
    if (!impl_->widget) return {};
    const WidgetSurface& w = impl_->widget->surface();
    auto one_line = [](std::string t, size_t most) {
        for (char& c : t)
            if (c == '\n' || c == '\r') c = ' ';
        if (t.size() > most) t = t.substr(0, most) + "...";
        return t;
    };
    std::string out = "tag " + (w.tag().empty() ? std::string("none") : w.tag()) + ", " + std::to_string(w.edits()) +
                      (w.edits() == 1 ? " edit" : " edits");
    if (!w.model_label().empty()) out += ", model " + w.model_label();
    if (w.error()) out += ", error " + w.error().code + ": " + one_line(w.error().message, 200);
    if (!w.turn_input_tokens().empty()) {
        out += ", tokens in";
        for (long long t : w.turn_input_tokens()) out += " " + std::to_string(t);
        out += ", out " + std::to_string(w.turn_output_tokens());
    }
    if (!w.reply().empty()) out += ", reply " + one_line(w.reply(), 200);
    return out;
}

std::string BlueprintPage::selection_json() const {
    const BlueprintSelection& sel = impl_->runtime->selection();
    if (sel.empty()) return {};
    return nlohmann::json{{"panel", sel.panel},
                          {"kind", sel.kind == BlueprintSelection::Kind::points ? "points" : "range"},
                          {"x0", sel.x0},
                          {"x1", sel.x1},
                          {"y0", sel.y0},
                          {"y1", sel.y1}}
        .dump();
}

void BlueprintPage::set_panel_overlay(PanelOverlay overlay) { impl_->panel_overlay = std::move(overlay); }

const std::string& BlueprintPage::focused_panel() const { return impl_->focused; }

void BlueprintPage::focus_panel(const std::string& panel_id) { impl_->focused = panel_id; }

void BlueprintPage::finish_tab_input(AppSession& session, SavePrompt& prompt) {
    if (impl_->has_blueprint && !impl_->from_file && !impl_->clicked_tab.empty())
        open_tab(session, prompt, impl_->clicked_tab);
}

bool BlueprintPage::tabs_busy(const SavePrompt& prompt) const {
    return prompt.waiting() || prompt.instruments.active() || impl_->request.valid() || impl_->tab_navigation.valid();
}

cb::Error BlueprintPage::open_tab(AppSession& session, SavePrompt& prompt, const std::string& target) {
    Impl& im = *impl_;
    const auto& tabs = prompt.instruments.tabs.list();
    const auto tab = std::find_if(tabs.begin(), tabs.end(), [&](const auto& t) { return t.id == target; });
    if (tab == tabs.end()) return {caliper_codes::kInstrumentNotFound, "The project has no tab for this instrument.", "args.id"};
    if (!tab->opens()) return {caliper_codes::kCommandNotAvailable, tab->refusal, "args.id"};
    if (tabs_busy(prompt)) return {caliper_codes::kCommandBusy, "The app window opens an instrument or waits for an answer."};
    im.tab_choice = std::make_shared<const std::string>(target);
    prompt.ask("open " + target, [this, &session, choice = std::weak_ptr(im.tab_choice)] {
        const auto id = choice.lock();
        cb::Session* s = session.session();
        if (!id || !s) return;
        auto command = instrument_command("instrument.open", *id, {"ui"});
        command.instrument_open_choice = choice;
        impl_->submit_open(*s, std::move(command), *id);
        impl_->tab_target = *id;
        impl_->tab_navigation = impl_->request;
    }, target, [this] { impl_->tab_choice.reset(); });   // An instrument that is open keeps its changes.
    return {};
}

void BlueprintPage::leave() {
    impl_->tab_choice.reset();
    impl_->tab_target.clear();
    // An open prompt closes with the page: its preview is discarded. The page
    // opens again out of build mode.
    if (impl_->widget) impl_->widget->surface().close();
    if (impl_->builder) impl_->builder->set_build_mode(false);
    impl_->focused.clear();
    impl_->runtime->clear_blueprint();
    impl_->document.reset();
    impl_->frame.reset();
    impl_->has_blueprint = false;
    impl_->from_file.reset();
    impl_->instrument_id.clear();
}

const std::string& BlueprintPage::title() const {
    return impl_->has_blueprint || impl_->project_name.empty() ? impl_->title : impl_->project_name;
}

const std::string& BlueprintPage::instrument_id() const {
    if (impl_->has_blueprint && impl_->app) impl_->refresh(*impl_->app);
    return impl_->instrument_id;
}

bool BlueprintPage::facts(const std::string& blueprint_path, BlueprintInstrumentFacts* out) {
    // One reading per file and change, on the frame thread.
    struct Kept {
        std::filesystem::file_time_type mtime;
        BlueprintInstrumentFacts facts;
    };
    static std::map<std::string, Kept> kept;
    std::error_code ec;
    const auto mtime = std::filesystem::last_write_time(blueprint_path, ec);
    if (ec) return false;
    auto it = kept.find(blueprint_path);
    if (it == kept.end() || it->second.mtime != mtime) {
        Kept k;
        k.mtime = mtime;
        const BlueprintFile file = read_blueprint_file(blueprint_path);
        if (file.ok) {
            k.facts.format = file.blueprint.version;
            k.facts.panels = file.blueprint.panels.size();
            k.facts.sources = file.blueprint.sources.size();
        } else {
            k.facts.error = file.reason;
        }
        if (kept.size() > 256) kept.clear();
        it = kept.insert_or_assign(blueprint_path, std::move(k)).first;
    }
    if (out) *out = it->second.facts;
    return true;
}

void BlueprintPage::shutdown() {
    // CaliperApp::cleanup() in application/application.cpp closes the session
    // before the renderer. The page releases its textures after renderer shutdown.
    // The inline surface must discard the preview without a command because
    // the session is closed. The surface must go before its runtime.
    impl_->unbind_renderers();
    if (impl_->app) impl_->app->set_camera_seam(nullptr);   // camera.get and camera.set end with the page
    if (impl_->widget) impl_->widget->surface().abandon();
    impl_->drop_widget();
    if (impl_->settings) impl_->settings->set_on_change(nullptr);
    impl_->settings = nullptr;
    impl_->builder.reset();
    if (impl_->runtime) impl_->runtime->shutdown_audio();
    impl_->runtime.reset();
    impl_->from_file.reset();
    impl_->frame.reset();
    impl_->document.reset();
    impl_->bound = nullptr;
    impl_->textures.reset();
}

std::shared_ptr<PanelRenderSeam> BlueprintPage::make_panel_renderer(std::function<cb::Session*()> session,
                                                                    SceneLayer scene_layer, BlueprintPage* page) {
    PanelRenderOffscreen::MixedSceneLookup mixed;
    if (page) {
        mixed = [im = page->impl_.get()](std::uint64_t document, const cb::blueprint::Panel& panel,
                                        const cb::PanelData& data, bool staged, const BlueprintLiveHost& host,
                                        std::string* why) -> std::shared_ptr<caliper_live_views::SceneView> {
            if (!im->runtime) {
                *why = "The blueprint page is closed";
                return {};
            }
            // This callback belongs to one window. A staged or preview document
            // cannot reuse a visible panel whose name happens to be the same.
            const bool private_scene = staged || !im->document || im->document->document != document;
            return im->runtime->mixed_scene_view(document, panel, data, private_scene, host, why);
        };
    }
    auto renderer = std::make_shared<PanelRenderOffscreen>(std::move(session), std::move(scene_layer), std::move(mixed));
    if (page) {
        auto& renderers = page->impl_->panel_renderers;
        renderers.erase(std::remove_if(renderers.begin(), renderers.end(), [](const auto& p) { return p.expired(); }),
                        renderers.end());
        renderers.push_back(renderer);
    }
    return renderer;
}

#else  // !CALIPER_WITH_BUILDER

// Without the builder there is no session and no blueprint: the page never opens.
struct BlueprintPage::Impl {
    std::string title;
    std::string focused;
};

BlueprintPage::BlueprintPage(bool) : impl_(std::make_unique<Impl>()) {}
BlueprintPage::~BlueprintPage() = default;
bool BlueprintPage::built() { return false; }
void BlueprintPage::draw_opening(bool, bool, std::string_view) {}
bool BlueprintPage::take_open(const AppSession&) { return false; }
bool BlueprintPage::opened_by_agent() const { return false; }
std::string BlueprintPage::browser_note() const { return {}; }
void BlueprintPage::set_status_note(const std::string&, const std::string&) {}
bool BlueprintPage::request_open(AppSession&, const std::string&, const caliper_api::CommandSource&) { return false; }
BlueprintPage::OpenReview BlueprintPage::open_review(AppSession&, const caliper_api::CommandSource&) { return OpenReview::opens; }
bool BlueprintPage::request_answered(std::string*, bool*) { return false; }
bool BlueprintPage::request_new(AppSession&, const std::string&) { return false; }
bool BlueprintPage::take_new() { return false; }
bool BlueprintPage::has_open_blueprint(AppSession&) { return false; }
std::string BlueprintPage::open_title(AppSession&) { return {}; }
bool BlueprintPage::has_unsaved_blueprint(AppSession&) { return false; }
bool BlueprintPage::importing() const { return false; }
void BlueprintPage::enter(AppSession&) {}
BlueprintPage::Result BlueprintPage::draw(AppSession&, const char*, JobsTray*, bool, SavePrompt*, bool, PageCapture*, bool) {
    return {};
}
bool BlueprintPage::build_mode() const { return false; }
bool BlueprintPage::draws_panels() const { return false; }
void BlueprintPage::set_build_mode(bool) {}
bool BlueprintPage::drop_files(AppSession&, const std::vector<std::string>&, std::string* why) {
    if (why) *why = "the builder is not in this build";
    return false;
}
BuilderPane* BlueprintPage::builder() { return nullptr; }
void BlueprintPage::set_hidden(bool) {}
void BlueprintPage::set_api_files(ApiFiles) {}
void BlueprintPage::set_chat(ChatPane*) {}
void BlueprintPage::set_agent_settings(AgentSettings*) {}
bool BlueprintPage::widget_action(const std::string&) { return false; }
void BlueprintPage::set_save_copy(std::function<bool(const std::string&, std::function<void()>)>) {}
void BlueprintPage::set_open_in_browser(std::function<std::string(const std::string&)>) {}
void BlueprintPage::set_new_instrument(std::function<void()>) {}
void BlueprintPage::set_run_control(std::function<void()>, bool) {}
void BlueprintPage::set_run_stop(caliper_builder::PageStop, std::function<void()>) {}
void BlueprintPage::set_project_name(std::string) {}
void BlueprintPage::set_dim_names(std::function<std::vector<std::string>(const std::string&)>) {}
void BlueprintPage::set_live_core(std::function<CaliperCore*()>) {}
void BlueprintPage::set_script_statuses(std::function<std::vector<caliper_builder::ProgramStatus>()>) {}
bool BlueprintPage::pick_scene(const std::string&, float, float) { return false; }
bool BlueprintPage::scene_ready(const std::string&) { return false; }
bool BlueprintPage::scene_probe(const std::string&, ScenePanelProbe*) { return false; }
std::string BlueprintPage::scene_panel_at(float, float) const { return {}; }
const BlueprintRuntime* BlueprintPage::stroke_runtime() const { return nullptr; }
std::optional<caliper_builder::PageInk> BlueprintPage::page_ink() const { return std::nullopt; }
std::string BlueprintPage::source_frame_json() const { return "{}"; }
const std::vector<std::string>& BlueprintPage::changed_ui_inputs() const {
    static const std::vector<std::string> empty;
    return empty;
}
bool BlueprintPage::item_rect(const std::string&, float*) const { return false; }
bool BlueprintPage::layout_settled(const SavePrompt*) const { return false; }
bool BlueprintPage::panel_rect(const std::string&, float*) const { return false; }
std::string BlueprintPage::widget_state() const { return "idle"; }
std::string BlueprintPage::widget_facts() const { return {}; }
std::string BlueprintPage::selection_json() const { return {}; }
void BlueprintPage::set_panel_overlay(PanelOverlay) {}
const std::string& BlueprintPage::focused_panel() const { return impl_->focused; }
void BlueprintPage::focus_panel(const std::string&) {}
void BlueprintPage::finish_tab_input(AppSession&, SavePrompt&) {}
void BlueprintPage::leave() {}
const std::string& BlueprintPage::title() const { return impl_->title; }
const std::string& BlueprintPage::instrument_id() const { return impl_->title; }
bool BlueprintPage::enter_file(AppSession&, const std::string&, std::string* error) {
    if (error) *error = "the builder is not in this build";
    return false;
}
bool BlueprintPage::facts(const std::string&, BlueprintInstrumentFacts*) { return false; }
void BlueprintPage::shutdown() {}
std::shared_ptr<PanelRenderSeam> BlueprintPage::make_panel_renderer(std::function<caliper_builder::Session*()>,
                                                                    SceneLayer, BlueprintPage*) {
    return nullptr;
}

#endif

}  // namespace caliper_host
