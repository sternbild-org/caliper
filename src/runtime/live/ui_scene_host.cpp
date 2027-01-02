// The scene host restores the borrowed view on both normal completion and abort.
#include "runtime/interface_engine/ui_panel_surface.h"
#include "runtime/live/ui_scene_host.h"

#include "caliper/live_net.h"
#include "compute/gfx/gfx.h"
#include "protocol/net/wire.h"
#include "runtime/interface_engine/ui_render_owner.h"
#include "runtime/live/camera_drag.h"
#include "runtime/live/camera_input.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/scene_overlays.h"
#include "runtime/live/live_views_scene.h"
#include "runtime/live/scene_source_snapshot.h"
#include "runtime/live/source_texture_cache.h"
#include "runtime/live/staged_marks.h"
#include "runtime/live/viewport_key_masks.h"
#include "runtime/live/viewport_overlays.h"
#include "runtime/live/viewport_picks.h"
#include "runtime/live/viewport_projection.h"
#include "runtime/scene/camera.h"
#include "runtime/scene/pick.h"
#include "runtime/scene/scene_palette.h"
#include "runtime/ui/sternbild_theme.h"

#if defined(CALIPER_HAVE_DRAW)
#include "runtime/draw/draw_host.h"
#include "runtime/draw/draw_runtime.h"
#include "runtime/draw/key_mask.h"
#endif

#include <imgui.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace caliper_live_views {
namespace {

constexpr int kMaxViewportTargetPx = 8192;
constexpr int kViewportResizeHysteresisPx = 8;
constexpr int kViewportIdleEvictFrames = 2;
constexpr std::size_t kMaxCachedViewports = 32;
#if defined(CALIPER_HAVE_DRAW)
class FilteredDrawFeed final : public caliper_draw::DrawFeed {
public:
    void configure(caliper_draw::DrawFeed* base, const std::string& program_filter) {
        if (base_ != base || filter_ != program_filter) {
            base_ = base;
            filter_ = program_filter;
            ++salt_;
        }
    }

    std::uint64_t revision() const override {
        const std::uint64_t r = base_ ? base_->revision() : 0ull;
        return r ^ (salt_ * 0x9e3779b97f4a7c15ull);
    }

    std::vector<caliper_draw::PanelProgram> programs() const override {
        std::vector<caliper_draw::PanelProgram> out;
        if (!base_)
            return out;
        for (caliper_draw::PanelProgram& p : base_->programs()) {
            if (filter_.empty() || p.instance.program == filter_)
                out.push_back(std::move(p));
        }
        return out;
    }

    void frame(caliper_draw::DrawRuntime& runtime, caliper_draw::FrameInputs* in) override {
        if (base_)
            base_->frame(runtime, in);
    }

    void status(const caliper_draw::DrawRuntime& runtime) override {
        if (base_)
            base_->status(runtime);
    }

    caliper_draw::DrawChecks checks() const override {
        return base_ ? base_->checks() : caliper_draw::DrawChecks::pieces();
    }

private:
    caliper_draw::DrawFeed* base_ = nullptr;
    std::string filter_;
    std::uint64_t salt_ = 1;
};
#endif

bool has_explicit_camera_opts(const caliper_ui::UiSceneOpts& opts) {
    return !opts.camera.empty() ||
           opts.y_down.has_value() ||
           opts.center_x.has_value() ||
           opts.center_y.has_value() ||
           opts.half_height.has_value() ||
           opts.target.has_value() ||
           opts.distance.has_value() ||
           opts.azimuth.has_value() ||
           opts.elevation.has_value() ||
           !opts.up.empty();
}

caliper_scene::ViewCamera build_initial_camera(
    const caliper_ui::UiSceneOpts& opts,
    bool want_3d,
    bool has_pan_zoom_program) {
    if (want_3d) {
        caliper_scene::Orbit o;
        o.up = (opts.up == "z") ? caliper_scene::Axis::PosZ : caliper_scene::Axis::PosY;
        if (opts.target.has_value()) {
            o.target[0] = (*opts.target)[0];
            o.target[1] = (*opts.target)[1];
            o.target[2] = (*opts.target)[2];
        }
        o.distance = opts.distance.value_or(3.0);
        if (opts.azimuth.has_value())
            o.azimuth = (*opts.azimuth) * caliper_scene::kPi / 180.0;
        if (opts.elevation.has_value())
            o.elevation = std::clamp(*opts.elevation, -89.0, 89.0) * caliper_scene::kPi / 180.0;
        return o;
    }

    caliper_scene::PanZoom pz;
    pz.y_down = opts.y_down.value_or(false);
    pz.center[0] = opts.center_x.value_or(0.0);
    pz.center[1] = opts.center_y.value_or(0.0);
    if (opts.half_height.has_value())
        pz.half_height = *opts.half_height;
    else
        pz.half_height = has_pan_zoom_program ? 1.0 : 1.25;
    return pz;
}

}  // namespace

struct UiSceneHost::Impl {
    struct ViewportKey {
        std::string panel_id;
        std::string viewport_id;
        bool operator<(const ViewportKey& o) const {
            if (panel_id != o.panel_id) return panel_id < o.panel_id;
            return viewport_id < o.viewport_id;
        }
    };

    struct ViewportEntry {
        std::unique_ptr<SceneView> owned_view;
        bool described = false;
        bool is_3d = false;
        std::string up_applied;
        bool camera_initialized = false;
        caliper_scene::ViewCamera initial_camera = caliper_scene::PanZoom{};

        // Interactive camera drag state.
        bool drag_down = false;
        int drag_button = 0;
        CameraPress<SceneCameraState> press;

        StagedMarks marks;
        ProgramPaths program_paths;          // of the borrowed live scene

#if defined(CALIPER_HAVE_DRAW)
        FilteredDrawFeed filtered_feed;
#endif

        ViewportPicks picks;
        PointLabelPositions label_positions;
        bool gesture_captured_this_frame = false;
        std::optional<caliper_ui::UiRegionGesture> last_region_gesture;
        int last_used_frame = 0;
        std::uint64_t last_used_seq = 0;
    };

    struct ActiveViewport {
        bool open = false;
        std::string panel_id;
        ViewportEntry* entry = nullptr;
        SceneView* view = nullptr;
        bool borrowed = false;
        bool saved_borrowed_state = false;
        bool prev_scale_bar = false;
        caliper_draw::DrawFeed* prev_draw_feed = nullptr;
        caliper_draw::KeyMasks* prev_key_masks = nullptr;
        caliper_draw::DrawFeed* feed = nullptr;
        bool has_pan_zoom_program = false;
        bool has_orbit_program = false;
        ImVec2 rmin{0.0f, 0.0f};
        ImVec2 rmax{0.0f, 0.0f};
        int want_w = 1;
        int want_h = 1;
        caliper_ui::UiSceneOpts opts;
        caliper_ui::UiCanvasInput canvas_input;
        caliper_ui::UiLookColors look;
    };

    caliper_gfx::Backend* gfx = nullptr;
    const caliper_gfx::ProgramDesc* programs = nullptr;
    SceneSourceSnapshot sources;
    bool panel_gpu_work = false;
    SourceTextureCache textures;
    bool piece = false;
    BackendOpener opener;
    float pixel_scale = 1.0f;
    DrawFeedResolver draw_feed_resolver;
    PanelSceneResolver panel_scene_resolver;
    LiveSceneResolver live_scene_resolver;
    BeforeDrawHook before_draw_hook;
    PreRenderWritesHook pre_render_writes_hook;
    PreRenderWritesExHook pre_render_writes_ex_hook;
    std::shared_ptr<const void> viewport_texture_lease;
    ViewportKeyMasks mask_state;

    void refresh_key_colors() {
        for (auto& [key, viewport] : viewports)
            if (viewport->owned_view) viewport->owned_view->refresh_key_colors();
    }

    std::map<ViewportKey, std::unique_ptr<ViewportEntry>> viewports;
    ActiveViewport active;
    bool next_suppress_left_drag = false;
    int fallback_frame = 0;
    std::uint64_t use_seq = 0;

    int current_frame() {
        return ImGui::GetCurrentContext() ? caliper_ui::UiPieceRenderOwner::frame() : ++fallback_frame;
    }

    void bind_view(SceneView& view) {
        if (active.borrowed) {
            active.saved_borrowed_state = true;
            active.prev_scale_bar = view.scale_bar_on();
            active.prev_draw_feed = view.draw_feed();
            active.prev_key_masks = view.key_masks();
        }
        view.set_scale_bar(active.opts.scale_bar.value_or(false));
        view.set_draw_feed(active.feed);
    }

    void restore_borrowed_view() {
        if (active.open && active.borrowed && active.view && active.saved_borrowed_state) {
            active.view->set_scale_bar(active.prev_scale_bar);
            active.view->set_draw_feed(active.prev_draw_feed);
            // The borrowed scene can outlive the live piece and its mask pool.
            if (piece) active.view->set_key_masks(active.prev_key_masks);
        }
        active.saved_borrowed_state = false;
    }

    void close_viewport() {
        restore_borrowed_view();
        active.open = false;
        active.entry = nullptr;
        active.view = nullptr;
    }

    SceneView* active_view() {
        if (!piece || !active.borrowed) return active.view;
        // A borrowed panel can disappear while the VM is suspended.
        SceneView* current = nullptr;
        if (!active.opts.panel.empty() && panel_scene_resolver)
            current = panel_scene_resolver(active.opts.panel).view;
        else if (!active.opts.live_scene.empty() && live_scene_resolver)
            current = live_scene_resolver(active.opts.live_scene).view;
        return current == active.view ? current : nullptr;
    }

    void evict_stale_viewports(int cur_frame, const ViewportKey& keep_key) {
        for (auto it = viewports.begin(); it != viewports.end();) {
            const bool is_keep = (it->first.panel_id == keep_key.panel_id &&
                                  it->first.viewport_id == keep_key.viewport_id);
            const bool is_active = (active.open && it->second && it->second.get() == active.entry);
            if (!is_keep && !is_active && it->second) {
                const int last = it->second->last_used_frame;
                if (cur_frame < last || (cur_frame - last) > kViewportIdleEvictFrames) {
                    it = viewports.erase(it);
                    continue;
                }
            }
            ++it;
        }
        while (viewports.size() > kMaxCachedViewports) {
            auto victim = viewports.end();
            for (auto it = viewports.begin(); it != viewports.end(); ++it) {
                const bool is_keep = (it->first.panel_id == keep_key.panel_id &&
                                      it->first.viewport_id == keep_key.viewport_id);
                const bool is_active = (active.open && it->second && it->second.get() == active.entry);
                if (is_keep || is_active || !it->second)
                    continue;
                if (victim == viewports.end() ||
                    it->second->last_used_seq < victim->second->last_used_seq) {
                    victim = it;
                }
            }
            if (victim == viewports.end())
                break;
            viewports.erase(victim);
        }
    }

    bool ensure_backend() {
        if (gfx && programs)
            return true;
        if (!opener)
            return false;
        caliper_gfx::Backend* b = nullptr;
        const caliper_gfx::ProgramDesc* p = nullptr;
        if (opener(&b, &p) && b && p) {
            gfx = b;
            programs = p;
            return true;
        }
        return false;
    }

    PickViewport pick_viewport(const ViewportEntry& vp) const {
        return {vp.marks, vp.program_paths, active.panel_id, active.rmin, active.rmax,
                active.want_w, active.want_h, active.has_pan_zoom_program, vp.is_3d,
                vp.drag_down, vp.gesture_captured_this_frame};
    }

    ViewportProjection projection(const SceneView& view) const {
        return {view, active.has_pan_zoom_program, active.rmin, active.rmax, active.want_w, active.want_h};
    }

    void draw_staged_key_highlights(
        ImDrawList* dl,
        const ViewportEntry& vp,
        const SceneView& view,
        ImVec2 p0,
        ImVec2 p1,
        const caliper_ui::UiLookColors& look,
        const std::optional<caliper_ui::UiPickData>& just_hovered,
        const std::optional<caliper_ui::UiPickData>& just_clicked) const {
        if (!dl || vp.marks.parts().empty())
            return;

        caliper_scene::Mat4 clip;
        if (!compute_viewport_clip(
                view, view.effective_camera(), active.has_pan_zoom_program, p0, p1,
                active.want_w, active.want_h, &clip, nullptr)) {
            return;
        }
        const double rect_w = std::max(1.0, static_cast<double>(p1.x - p0.x));
        const double rect_h = std::max(1.0, static_cast<double>(p1.y - p0.y));
        const ImU32 accent = look.accent ? look.accent : sternbild::col::bronze;
        const ImU32 focus = sternbild::col::focus;

        auto pick_colors = [&](bool hov, bool sel, ImU32* ring_out, ImU32* halo_out) {
            if (sel && hov) {
                *ring_out = accent;
                *halo_out = sternbild::with_alpha(focus, 110);
            } else if (sel) {
                *ring_out = accent;
                *halo_out = sternbild::with_alpha(accent, 84);
            } else {
                *ring_out = focus;
                *halo_out = sternbild::with_alpha(focus, 88);
            }
        };

        auto proj_screen = [&](double x, double y, double z, ImVec2* out_pt) -> bool {
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
                return false;
            double hp[4] = {};
            caliper_scene::transform_h(clip, {x, y, z}, hp);
            if (!std::isfinite(hp[3]) || hp[3] <= 1e-9)
                return false;
            const double nx = hp[0] / hp[3];
            const double ny = hp[1] / hp[3];
            if (!std::isfinite(nx) || !std::isfinite(ny))
                return false;
            out_pt->x = p0.x + static_cast<float>((nx + 1.0) * 0.5 * rect_w);
            out_pt->y = p0.y + static_cast<float>((1.0 - ny) * 0.5 * rect_h);
            return true;
        };

        bool pushed_clip = false;
        auto ensure_clip = [&]() {
            if (!pushed_clip) {
                dl->PushClipRect(p0, p1, true);
                pushed_clip = true;
            }
        };

        for (const auto& kv : vp.marks.parts()) {
            const StagedMarkPart& part = kv.second;
            if (!part.auto_highlight || part.key_space.empty() || part.count == 0)
                continue;

            const auto* snap = mask_state.find(part.key_space);
            const bool jh_match = just_hovered.has_value() && just_hovered->space.value_or("") == part.key_space;
            const bool jc_match = just_clicked.has_value() && just_clicked->space.value_or("") == part.key_space;
            if (!snap && !jh_match && !jc_match)
                continue;

            auto match_pick = [](const std::optional<caliper_ui::UiPickData>& d, const caliper_ui::UiPickKey& k) {
                if (!d.has_value())
                    return false;
                if (!d->keys.empty()) {
                    for (const auto& item : d->keys) {
                        if (item == k)
                            return true;
                    }
                    return false;
                }
                if (d->key.has_value())
                    return *d->key == k;
                if (d->index.has_value())
                    return caliper_ui::UiPickKey::from_int(*d->index) == k;
                return false;
            };

            if (part.is_lines && !part.strip) {
                const std::size_t seg_count = part.count / 2u;
                if (seg_count == 0)
                    continue;
                std::vector<std::tuple<std::size_t, bool, bool>> active_segs;
                if (!part.single_key.has_value() && part.keys.empty()) {
                    std::map<std::size_t, std::pair<bool, bool>> by_seg;
                    auto collect_pk = [&](const std::optional<caliper_ui::UiPickData>& d, bool is_sel) {
                        if (!d.has_value())
                            return;
                        auto add_k = [&](const caliper_ui::UiPickKey& k) {
                            if (auto iv = k.as_int(); iv.has_value() && *iv >= 0 && static_cast<std::size_t>(*iv) < part.count) {
                                const std::size_t seg = static_cast<std::size_t>(*iv) / 2u;
                                if (seg < seg_count) {
                                    auto& fl = by_seg[seg];
                                    if (is_sel) fl.second = true; else fl.first = true;
                                }
                            }
                        };
                        if (!d->keys.empty()) {
                            for (const auto& item : d->keys) add_k(item);
                        } else if (d->key.has_value()) {
                            add_k(*d->key);
                        } else if (d->index.has_value()) {
                            add_k(caliper_ui::UiPickKey::from_int(*d->index));
                        }
                    };
                    if (snap) {
                        collect_pk(snap->hovered, false);
                        collect_pk(snap->selection, true);
                    }
                    if (jh_match) collect_pk(just_hovered, false);
                    if (jc_match) collect_pk(just_clicked, true);
                    for (const auto& [seg, fl] : by_seg)
                        active_segs.emplace_back(seg, fl.first, fl.second);
                } else if (part.single_key.has_value()) {
                    const bool is_hov = (snap && snap->is_key_hovered(*part.single_key)) ||
                                        (jh_match && match_pick(just_hovered, *part.single_key));
                    const bool is_sel = (snap && snap->is_key_selected(*part.single_key)) ||
                                        (jc_match && match_pick(just_clicked, *part.single_key));
                    if (is_hov || is_sel) {
                        const std::size_t lim = std::min<std::size_t>(seg_count, 4096u);
                        for (std::size_t s = 0; s < lim; ++s)
                            active_segs.emplace_back(s, is_hov, is_sel);
                    }
                } else if (part.is_segment_keyed()) {
                    const std::size_t lim = std::min(seg_count, part.keys.size());
                    for (std::size_t s = 0; s < lim; ++s) {
                        const bool is_hov = (snap && snap->is_key_hovered(part.keys[s])) ||
                                            (jh_match && match_pick(just_hovered, part.keys[s]));
                        const bool is_sel = (snap && snap->is_key_selected(part.keys[s])) ||
                                            (jc_match && match_pick(just_clicked, part.keys[s]));
                        if (is_hov || is_sel)
                            active_segs.emplace_back(s, is_hov, is_sel);
                    }
                } else {
                    for (std::size_t s = 0; s < seg_count; ++s) {
                        const std::size_t i0 = s * 2u;
                        const std::size_t i1 = i0 + 1u;
                        const bool h0 = i0 < part.keys.size() &&
                            ((snap && snap->is_key_hovered(part.keys[i0])) ||
                             (jh_match && match_pick(just_hovered, part.keys[i0])));
                        const bool h1 = i1 < part.keys.size() &&
                            ((snap && snap->is_key_hovered(part.keys[i1])) ||
                             (jh_match && match_pick(just_hovered, part.keys[i1])));
                        const bool s0 = i0 < part.keys.size() &&
                            ((snap && snap->is_key_selected(part.keys[i0])) ||
                             (jc_match && match_pick(just_clicked, part.keys[i0])));
                        const bool s1 = i1 < part.keys.size() &&
                            ((snap && snap->is_key_selected(part.keys[i1])) ||
                             (jc_match && match_pick(just_clicked, part.keys[i1])));
                        if (h0 || h1 || s0 || s1)
                            active_segs.emplace_back(s, h0 || h1, s0 || s1);
                    }
                }
                if (active_segs.empty())
                    continue;
                ensure_clip();
                const float w = std::max(2.0f, part.size_px);
                for (const auto& [seg, is_hov, is_sel] : active_segs) {
                    const std::size_t i0 = seg * 2u;
                    const std::size_t i1 = i0 + 1u;
                    if (i1 >= part.count)
                        continue;
                    ImU32 ring = 0;
                    ImU32 halo = 0;
                    pick_colors(is_hov, is_sel, &ring, &halo);
                    const auto a = part.read_pos(i0);
                    const auto b = part.read_pos(i1);
                    ImVec2 sa, sb;
                    if (proj_screen(a[0], a[1], a[2], &sa) && proj_screen(b[0], b[1], b[2], &sb)) {
                        dl->AddLine(sa, sb, is_sel ? sternbild::with_alpha(ring, 150) : halo,
                                    is_sel ? (w + 8.0f) : (w + 5.5f));
                        dl->AddLine(sa, sb, ring, is_sel ? (w + 3.0f) : (w + 1.8f));
                        if (is_sel) {
                            dl->AddLine(sa, sb, sternbild::with_alpha(sternbild::col::parchment, 210), 1.2f);
                        }
                    }
                }
                continue;
            }

            std::vector<std::tuple<std::size_t, bool, bool>> active_indices;
            if (!part.single_key.has_value() && part.keys.empty()) {
                std::map<std::size_t, std::pair<bool, bool>> by_idx;
                auto collect_pk = [&](const std::optional<caliper_ui::UiPickData>& d, bool is_sel) {
                    if (!d.has_value())
                        return;
                    auto add_k = [&](const caliper_ui::UiPickKey& k) {
                        if (auto iv = k.as_int(); iv.has_value() && *iv >= 0 && static_cast<std::size_t>(*iv) < part.count) {
                            auto& fl = by_idx[static_cast<std::size_t>(*iv)];
                            if (is_sel) fl.second = true; else fl.first = true;
                        }
                    };
                    if (!d->keys.empty()) {
                        for (const auto& item : d->keys) add_k(item);
                    } else if (d->key.has_value()) {
                        add_k(*d->key);
                    } else if (d->index.has_value()) {
                        add_k(caliper_ui::UiPickKey::from_int(*d->index));
                    }
                };
                if (snap) {
                    collect_pk(snap->hovered, false);
                    collect_pk(snap->selection, true);
                }
                if (jh_match) collect_pk(just_hovered, false);
                if (jc_match) collect_pk(just_clicked, true);
                for (const auto& [idx, fl] : by_idx)
                    active_indices.emplace_back(idx, fl.first, fl.second);
            } else if (part.single_key.has_value()) {
                const bool is_hov = (snap && snap->is_key_hovered(*part.single_key)) ||
                                    (jh_match && match_pick(just_hovered, *part.single_key));
                const bool is_sel = (snap && snap->is_key_selected(*part.single_key)) ||
                                    (jc_match && match_pick(just_clicked, *part.single_key));
                if (is_hov || is_sel) {
                    const std::size_t lim = std::min<std::size_t>(part.count, 4096u);
                    for (std::size_t i = 0; i < lim; ++i)
                        active_indices.emplace_back(i, is_hov, is_sel);
                }
            } else {
                const std::size_t lim = std::min(part.count, part.keys.size());
                for (std::size_t i = 0; i < lim; ++i) {
                    const bool is_hov = (snap && snap->is_key_hovered(part.keys[i])) ||
                                        (jh_match && match_pick(just_hovered, part.keys[i]));
                    const bool is_sel = (snap && snap->is_key_selected(part.keys[i])) ||
                                        (jc_match && match_pick(just_clicked, part.keys[i]));
                    if (is_hov || is_sel)
                        active_indices.emplace_back(i, is_hov, is_sel);
                }
            }

            if (active_indices.empty())
                continue;

            ensure_clip();
            if (!part.is_lines) {
                const float r = std::max(4.0f, part.size_px * 0.5f);
                for (const auto& [idx, is_hov, is_sel] : active_indices) {
                    const auto pos = part.read_pos(idx);
                    ImVec2 sp;
                    if (!proj_screen(pos[0], pos[1], pos[2], &sp))
                        continue;
                    ImU32 ring = 0;
                    ImU32 halo = 0;
                    pick_colors(is_hov, is_sel, &ring, &halo);
                    if (is_sel) {
                        dl->AddCircleFilled(sp, r + 8.5f, sternbild::with_alpha(ring, 150), 24);
                        dl->AddCircle(sp, r + 5.5f, ring, 24, 2.8f);
                        dl->AddCircle(sp, r + 8.0f, sternbild::with_alpha(sternbild::col::parchment, 220), 24, 1.2f);
                    } else {
                        dl->AddCircleFilled(sp, r + 6.0f, halo, 24);
                        dl->AddCircle(sp, r + 3.5f, ring, 24, 2.0f);
                    }
                }
            } else {
                const float w = std::max(2.0f, part.size_px);
                for (const auto& [idx, is_hov, is_sel] : active_indices) {
                    ImU32 ring = 0;
                    ImU32 halo = 0;
                    pick_colors(is_hov, is_sel, &ring, &halo);
                    std::size_t i0 = idx;
                    std::size_t i1 = idx + 1;
                    if (!part.strip) {
                        i0 = idx * 2u;
                        i1 = i0 + 1u;
                    }
                    if (i0 < part.count && i1 < part.count) {
                        const auto a = part.read_pos(i0);
                        const auto b = part.read_pos(i1);
                        ImVec2 sa, sb;
                        if (proj_screen(a[0], a[1], a[2], &sa) && proj_screen(b[0], b[1], b[2], &sb)) {
                            dl->AddLine(sa, sb, is_sel ? sternbild::with_alpha(ring, 150) : halo,
                                        is_sel ? (w + 8.0f) : (w + 5.5f));
                            dl->AddLine(sa, sb, ring, is_sel ? (w + 3.0f) : (w + 1.8f));
                            if (is_sel) {
                                dl->AddLine(sa, sb, sternbild::with_alpha(sternbild::col::parchment, 210), 1.2f);
                            }
                        }
                    } else if (idx < part.count) {
                        const auto a = part.read_pos(idx);
                        ImVec2 sa;
                        if (proj_screen(a[0], a[1], a[2], &sa)) {
                            dl->AddCircleFilled(sa, w + 5.0f, halo, 20);
                            dl->AddCircle(sa, w + 3.0f, ring, 20, 2.0f);
                        }
                    }
                }
            }
        }

        if (pushed_clip)
            dl->PopClipRect();
    }
};

UiSceneHost::UiSceneHost() : impl_(std::make_unique<Impl>()) {}

UiSceneHost::~UiSceneHost() {
    reset();
}

void UiSceneHost::set_backend(caliper_gfx::Backend* gfx, const caliper_gfx::ProgramDesc* programs) {
    if (impl_->gfx != gfx || impl_->programs != programs)
        reset();
    impl_->gfx = gfx;
    impl_->programs = programs;
}

void UiSceneHost::set_backend_opener(BackendOpener opener) {
    impl_->opener = std::move(opener);
}

void UiSceneHost::set_pixel_scale(float scale) {
    impl_->pixel_scale = (scale > 0.0f && std::isfinite(scale)) ? scale : 1.0f;
}

void UiSceneHost::set_draw_feed_resolver(DrawFeedResolver fn) {
    impl_->draw_feed_resolver = std::move(fn);
}

void UiSceneHost::set_panel_scene_resolver(PanelSceneResolver fn) {
    impl_->panel_scene_resolver = std::move(fn);
}

void UiSceneHost::set_live_scene_resolver(LiveSceneResolver fn) {
    impl_->live_scene_resolver = std::move(fn);
}

void UiSceneHost::set_before_draw_hook(BeforeDrawHook fn) {
    impl_->before_draw_hook = std::move(fn);
}

void UiSceneHost::set_pre_render_writes_hook(PreRenderWritesHook fn) {
    impl_->pre_render_writes_hook = std::move(fn);
}

void UiSceneHost::set_pre_render_writes_ex_hook(PreRenderWritesExHook fn) {
    impl_->pre_render_writes_ex_hook = std::move(fn);
}

void UiSceneHost::set_key_spaces(const std::map<std::string, caliper_ui::UiKeySpaceSnapshot>* spaces) {
    impl_->mask_state.set_key_spaces(spaces, [this] { impl_->refresh_key_colors(); });
}

std::unique_ptr<UiSceneHost> UiSceneHost::make_piece_host() const {
    auto host = std::make_unique<UiSceneHost>();
    host->impl_->piece = true;
    host->set_backend_opener(impl_->opener);
    host->set_draw_feed_resolver(impl_->draw_feed_resolver);
    host->set_panel_scene_resolver(impl_->panel_scene_resolver);
    host->set_live_scene_resolver(impl_->live_scene_resolver);
    return host;
}

void UiSceneHost::reset() {
    retire_piece();
    impl_->textures.release(impl_->gfx);
}

void UiSceneHost::retire_piece() {
    // Cached image leases can still belong to the last complete body.
    // Camera gestures, readbacks and staged marks belong to the old VM.
    impl_->mask_state.retire_piece();
    impl_->restore_borrowed_view();
    impl_->active = Impl::ActiveViewport{};
    impl_->next_suppress_left_drag = false;
    impl_->viewport_texture_lease.reset();
    impl_->viewports.clear();
    impl_->mask_state.release();
    begin_panel_frame();
}

void UiSceneHost::track_key_highlight(std::string_view space, const caliper_ui::UiPickKey& key,
                                     std::function<void(bool, bool)> update) {
    impl_->mask_state.track_key_highlight(space, key, std::move(update));
}

caliper_draw::KeyMasks* UiSceneHost::ensure_key_masks() {
    if (!key_masks() && impl_->ensure_backend())
        impl_->mask_state.open(*impl_->gfx, impl_->programs);
    return key_masks();
}

bool UiSceneHost::begin_key_mask_frame() {
    return impl_->mask_state.begin_key_mask_frame();
}

void UiSceneHost::finish_key_mask_frame(bool commit) {
    impl_->mask_state.finish_key_mask_frame(commit, [this] { impl_->refresh_key_colors(); });
}

void UiSceneHost::skip_key_mask_merge(const std::set<std::string>& spaces) {
    impl_->mask_state.skip_key_mask_merge(spaces);
}

std::set<std::string> UiSceneHost::mutated_key_mask_spaces() const {
    return impl_->mask_state.mutated_key_mask_spaces();
}

std::shared_ptr<const void> UiSceneHost::capture_key_mask_selection(const std::string& space) {
    return impl_->mask_state.capture_key_mask_selection(space);
}

void UiSceneHost::apply_captured_key_mask(const std::string& space,
                                          const std::shared_ptr<const void>& capture) {
    ensure_key_masks();
    impl_->mask_state.apply_captured_key_mask(space, capture, [this] { impl_->refresh_key_colors(); });
}

std::uint64_t UiSceneHost::key_mask_readback_bytes() const {
    return impl_->mask_state.key_mask_readback_bytes();
}

std::uint64_t UiSceneHost::key_mask_memory() const {
    return impl_->mask_state.key_mask_memory();
}

void UiSceneHost::flush_key_masks() {
    impl_->mask_state.flush([this] { impl_->refresh_key_colors(); });
}

caliper_draw::KeyMasks* UiSceneHost::key_masks() const {
    return impl_->mask_state.get();
}

std::shared_ptr<const caliper_pick::MaskSnapshot> UiSceneHost::key_mask_snapshot(std::string_view space) {
    return impl_->mask_state.key_mask_snapshot(space);
}

void UiSceneHost::merge_key_masks(std::map<std::string, caliper_ui::UiKeySpaceSnapshot>* spaces) {
    impl_->mask_state.merge_key_masks(spaces);
}

SceneView* UiSceneHost::viewport_scene(const std::string& panel_id, const std::string& viewport_id) const {
    const auto it = impl_->viewports.find(Impl::ViewportKey{panel_id, viewport_id});
    if (it == impl_->viewports.end() || !it->second)
        return nullptr;
    return it->second->owned_view.get();
}

bool UiSceneHost::has_pending_click_pick() const {
    for (const auto& [key, vp] : impl_->viewports) {
        (void)key;
        if (vp && vp->picks.has_pending_click())
            return true;
    }
    return false;
}

std::optional<caliper_ui::UiRegionGesture> UiSceneHost::viewport_region_gesture(
    const std::string& panel_id,
    const std::string& viewport_id) const {
    const auto it = impl_->viewports.find(Impl::ViewportKey{panel_id, viewport_id});
    if (it == impl_->viewports.end() || !it->second)
        return std::nullopt;
    return it->second->last_region_gesture;
}

std::vector<caliper::BoundSource> UiSceneHost::panel_sources(std::string_view panel) const {
    auto* feed = impl_->draw_feed_resolver ? impl_->draw_feed_resolver(std::string(panel)) : nullptr;
    return feed ? feed->sources() : std::vector<caliper::BoundSource>{};
}

std::vector<caliper::BoundSource> UiSceneHost::frame_sources() const {
    return impl_->sources.frame_states(impl_->piece);
}

std::vector<caliper::BoundSource> UiSceneHost::current_sources(std::shared_ptr<const SourceSnapshot> snapshot) const {
    return impl_->sources.current_sources(std::move(snapshot), impl_->draw_feed_resolver);
}

std::shared_ptr<const caliper_ui::UiSceneProvider::SourceSnapshot> UiSceneHost::snapshot_sources(std::string_view panel) const {
    return impl_->sources.snapshot_sources(panel, impl_->draw_feed_resolver);
}

void UiSceneHost::use_source_snapshot(std::shared_ptr<const SourceSnapshot> snapshot) {
    impl_->sources.use_source_snapshot(std::move(snapshot));
}

void UiSceneHost::begin_panel_frame() {
    impl_->panel_gpu_work = false;
    impl_->textures.begin_frame();
    impl_->sources.begin_frame();
}

void UiSceneHost::set_source_texture_budget(std::size_t bytes) {
    impl_->textures.set_budget(bytes);
}

bool UiSceneHost::source_texture_guard_exceeded() const {
    return impl_->textures.guard_exceeded();
}

std::size_t UiSceneHost::source_texture_memory(std::string_view panel) const {
    return impl_->textures.memory(panel);
}

std::function<bool()> UiSceneHost::end_panel_frame() {
    if (!impl_->panel_gpu_work || !impl_->gfx) return {};
    auto* gfx = impl_->gfx;
    const auto serial = gfx->submit(caliper_gfx::Frame{});
    return [gfx, serial] { return serial != 0 && gfx->completed(serial); };
}

caliper_ui::UiSceneProvider::BeginResult UiSceneHost::begin_viewport(
    std::string_view panel_id,
    std::string_view viewport_id,
    ImVec2 rmin,
    ImVec2 rmax,
    const caliper_ui::UiSceneOpts& opts,
    const caliper_ui::UiCanvasInput& canvas_input,
    const caliper_ui::UiLookColors& look) {
    BeginResult res;
    res.ok = false;
    res.input.canvas = canvas_input;

    const float rect_w = rmax.x - rmin.x;
    const float rect_h = rmax.y - rmin.y;
    if (rect_w < 2.0f || rect_h < 2.0f)
        return res;

    const int cur_frame = impl_->current_frame();
    impl_->textures.collect(impl_->gfx, cur_frame);
    Impl::ViewportKey key{std::string(panel_id), std::string(viewport_id)};
    impl_->evict_stale_viewports(cur_frame, key);
    std::unique_ptr<Impl::ViewportEntry>& slot = impl_->viewports[key];
    if (!slot)
        slot = std::make_unique<Impl::ViewportEntry>();
    Impl::ViewportEntry& vp = *slot;
    vp.last_used_frame = cur_frame;
    vp.last_used_seq = ++impl_->use_seq;
    impl_->evict_stale_viewports(cur_frame, key);

    // Resolve view source and draw feed.
    SceneView* view = nullptr;
    caliper_draw::DrawFeed* base_feed = nullptr;
    bool borrowed = false;

    if (!opts.panel.empty()) {
        borrowed = true;
        if (impl_->panel_scene_resolver) {
            BorrowedScene b = impl_->panel_scene_resolver(opts.panel);
            view = b.view;
            vp.program_paths = std::move(b.program_paths);
            base_feed = b.feed;
            impl_->sources.add_borrowed(b.sources);
        }
    } else if (!opts.live_scene.empty()) {
        borrowed = true;
        if (impl_->live_scene_resolver) {
            BorrowedScene b = impl_->live_scene_resolver(opts.live_scene);
            view = b.view;
            vp.program_paths = std::move(b.program_paths);
        }
    } else {
        if (!vp.owned_view) {
            if (impl_->ensure_backend()) {
                auto owned = std::make_unique<SceneView>(*impl_->gfx, impl_->programs);
                std::string err;
                if (owned->init(&err)) {
                    vp.owned_view = std::move(owned);
                    vp.described = false;
                    vp.camera_initialized = false;
                    vp.marks.reset_paths();
                }
            }
        }
        view = vp.owned_view.get();
        if (impl_->draw_feed_resolver)
            base_feed = impl_->draw_feed_resolver(key.panel_id);
    }

    base_feed = impl_->sources.resolve_feed(base_feed, impl_->piece, opts.panel, key.panel_id);
    caliper_draw::DrawFeed* effective_feed = base_feed;
    bool has_pan_zoom_program = false;
    bool has_orbit_program = false;
#if defined(CALIPER_HAVE_DRAW)
    if (base_feed && !opts.program.empty()) {
        vp.filtered_feed.configure(base_feed, opts.program);
        effective_feed = &vp.filtered_feed;
    }
    if (effective_feed) {
        for (const caliper_draw::PanelProgram& p : effective_feed->programs()) {
            if (!p.refused.ok() || !p.piece.draw.has_value())
                continue;
            const auto mode = p.piece.draw->camera;
            if (mode == caliper_builder::blueprint::CameraMode::pan_zoom)
                has_pan_zoom_program = true;
            else if (mode == caliper_builder::blueprint::CameraMode::orbit)
                has_orbit_program = true;
        }
    }
#endif

    const float scale = impl_->pixel_scale > 0.0f ? impl_->pixel_scale : 1.0f;
    int want_w = std::clamp(static_cast<int>(std::round(rect_w * scale)), 1, kMaxViewportTargetPx);
    int want_h = std::clamp(static_cast<int>(std::round(rect_h * scale)), 1, kMaxViewportTargetPx);
    if (view && view->has_target() &&
        std::abs(want_w - static_cast<int>(view->width())) <= kViewportResizeHysteresisPx &&
        std::abs(want_h - static_cast<int>(view->height())) <= kViewportResizeHysteresisPx) {
        want_w = static_cast<int>(view->width());
        want_h = static_cast<int>(view->height());
    }

    if (view) {
        if (vp.picks.adopt_view_serial(view->serial())) {
            vp.drag_down = false;
            vp.press = {};
        }

        if (!borrowed) {
            const bool want_3d = (opts.camera == "orbit") || (opts.camera.empty() && has_orbit_program);
            const std::string want_up = (opts.up == "z") ? "+z" : "+y";
            if (!vp.described || vp.is_3d != want_3d || vp.up_applied != want_up) {
                caliper_net::wire::SceneView desc;
                desc.space = want_3d ? CALIPER_NET_SPACE_3D : CALIPER_NET_SPACE_2D;
                desc.up = want_up;
                view->describe(desc);
                vp.described = true;
                vp.is_3d = want_3d;
                vp.up_applied = want_up;
                vp.camera_initialized = false;
                vp.marks.reset_paths();
            }

            if (!vp.camera_initialized || opts.lock_view) {
                const caliper_scene::ViewCamera cam =
                    build_initial_camera(opts, vp.is_3d, has_pan_zoom_program);
                vp.initial_camera = cam;
                if (!vp.camera_initialized || !same_camera(view->camera(), cam) || !view->moved())
                    view->restore_camera(cam, /*moved=*/true);
                vp.camera_initialized = true;
            }
        } else if (opts.lock_view || (!vp.camera_initialized && has_explicit_camera_opts(opts))) {
            const bool want_3d = (opts.camera == "orbit") ||
                                 (opts.camera.empty() && view->tree().space() == caliper_scene::Space::k3D);
            const caliper_scene::ViewCamera cam =
                build_initial_camera(opts, want_3d, has_pan_zoom_program);
            vp.initial_camera = cam;
            if (!vp.camera_initialized || !same_camera(view->camera(), cam))
                view->restore_camera(cam, /*moved=*/true);
            vp.camera_initialized = true;
        }

        // Interactive camera input (skipped when interactive == false or lock_view == true).
        const bool suppress_left_drag = impl_->next_suppress_left_drag;
        impl_->next_suppress_left_drag = false;
        vp.gesture_captured_this_frame = false;
        const bool interactive = opts.interactive.value_or(true) && !opts.lock_view;
        if (interactive) {
            const ImGuiIO& io = ImGui::GetIO();
            const bool valid = ImGui::IsMousePosValid(&io.MousePos);
            if (ImGui::IsItemActivated() && valid) {
                const int clicked_button = ImGui::IsMouseClicked(ImGuiMouseButton_Right)    ? 1
                                         : ImGui::IsMouseClicked(ImGuiMouseButton_Middle) ? 2
                                                                                          : 0;
                if (!(suppress_left_drag && clicked_button == 0)) {
                    vp.drag_down = true;
                    vp.drag_button = clicked_button;
                    vp.press = {};
                    camera_press_begin(vp.press, ScenePress{*view}, io.MousePos.x, io.MousePos.y);
                }
            }
            const bool is_pan =
                vp.drag_button != 0 || io.KeyAlt || io.KeyCtrl ||
                std::holds_alternative<caliper_scene::PanZoom>(view->camera());
            ScenePress press_view{*view, rect_h, is_pan};
            if (vp.drag_down) {
                const bool released = !ImGui::IsMouseDown(vp.drag_button);
                camera_press_input(vp.press, press_view, vp.drag_button, released);
                if (released)
                    vp.drag_down = false;
            }
            if (canvas_input.hovered && canvas_input.wheel != 0.0f) {
                const float mx = (canvas_input.x / rect_w) * 2.0f - 1.0f;
                const float my = 1.0f - (canvas_input.y / rect_h) * 2.0f;
                camera_press_change(vp.press, press_view, [&] {
                    view->zoom(canvas_input.wheel, mx, my, rect_w, rect_h);
                });
            }
            if (canvas_input.double_clicked.left && !suppress_left_drag) {
                camera_press_change(vp.press, press_view, [&] {
                    if (!borrowed && has_explicit_camera_opts(opts))
                        view->restore_camera(vp.initial_camera, /*moved=*/true);
                    else
                        view->fit();
                });
            }
        } else {
            vp.drag_down = false;
            vp.press = {};
        }
    } else {
        impl_->next_suppress_left_drag = false;
        vp.gesture_captured_this_frame = false;
    }

    vp.marks.begin_frame();

    impl_->active = Impl::ActiveViewport{};
    impl_->active.open = true;
    impl_->active.panel_id = std::string(panel_id);
    impl_->active.entry = &vp;
    impl_->active.view = view;
    impl_->active.borrowed = borrowed;
    impl_->active.feed = effective_feed;
    impl_->active.has_pan_zoom_program = has_pan_zoom_program;
    impl_->active.has_orbit_program = has_orbit_program;
    impl_->active.rmin = rmin;
    impl_->active.rmax = rmax;
    impl_->active.want_w = want_w;
    impl_->active.want_h = want_h;
    impl_->active.opts = opts;
    impl_->active.canvas_input = canvas_input;
    impl_->active.look = look;

    // Poll any in-flight GPU pick from the previous frame before scene.input() is read.
    if (view) {
        impl_->bind_view(*view);
        view->poll();
        if (!canvas_input.hovered)
            vp.picks.cancel_pending_hover_pick(*view);
        vp.picks.poll_pending_pick(*view, impl_->pick_viewport(vp));
    }

    res.ok = true;
    res.input.canvas = canvas_input;
    res.input.pick = vp.picks.click();
    res.input.hover_pick = vp.picks.hover();
    if (impl_->piece) impl_->restore_borrowed_view();
    return res;
}

void UiSceneHost::stage_points(std::string_view part_id, const caliper_ui::UiScenePoints& pts) {
    if (!impl_->active.open || !impl_->active.entry || !impl_->active.view || impl_->active.borrowed)
        return;
    Impl::ViewportEntry& vp = *impl_->active.entry;
    vp.marks.stage_points(*impl_->active.view, vp.is_3d, impl_->active.look, part_id, pts);
}

void UiSceneHost::stage_lines(std::string_view part_id, const caliper_ui::UiSceneLines& lines) {
    if (!impl_->active.open || !impl_->active.entry || !impl_->active.view || impl_->active.borrowed)
        return;
    Impl::ViewportEntry& vp = *impl_->active.entry;
    vp.marks.stage_lines(*impl_->active.view, vp.is_3d, impl_->active.look, part_id, lines);
}

void UiSceneHost::stage_points_source(
    std::string_view part_id,
    const caliper_ui::UiSceneSourcePoints& pts) {
    if (!impl_->active.open || !impl_->active.entry || !impl_->active.view || impl_->active.borrowed)
        return;
    Impl::ViewportEntry& vp = *impl_->active.entry;
    vp.marks.stage_points_source(*impl_->active.view, vp.is_3d, impl_->active.look, part_id, pts);
}

void UiSceneHost::stage_lines_source(
    std::string_view part_id,
    const caliper_ui::UiSceneSourceLines& lines) {
    if (!impl_->active.open || !impl_->active.entry || !impl_->active.view || impl_->active.borrowed)
        return;
    Impl::ViewportEntry& vp = *impl_->active.entry;
    vp.marks.stage_lines_source(*impl_->active.view, vp.is_3d, impl_->active.look, part_id, lines);
}

UiSceneHost::ResolvedTexture UiSceneHost::resolve_source_texture(
    std::string_view panel_id,
    std::string_view widget_id,
    const caliper_ui::UiSourceImageRequest& req) {
    if (!impl_->ensure_backend())
        return {};
    auto result = impl_->textures.resolve(impl_->gfx, impl_->programs, panel_id, widget_id, req,
                                          [this] { return impl_->current_frame(); });
    impl_->panel_gpu_work |= result.gpu_work;
    return std::move(result.texture);
}

std::unique_ptr<const caliper_ui::UiPieceProjection> UiSceneHost::piece_projection() const {
    // A borrowed view can change between requests on behalf of another panel.
    const auto& active = impl_->active;
    if (!active.open || active.borrowed || !active.view) return {};
    return std::make_unique<ViewportProjection>(impl_->projection(*active.view));
}

std::pair<float, float> UiSceneHost::world_to_pixels(double x, double y, double z) const {
    if (!impl_->active.open || !impl_->active_view())
        return {0.0f, 0.0f};
    return impl_->projection(*impl_->active.view).world_to_pixels(x, y, z);
}

std::tuple<double, double, double> UiSceneHost::pixels_to_world(float px, float py, double z) const {
    if (!impl_->active.open || !impl_->active_view())
        return {0.0, 0.0, z};
    return impl_->projection(*impl_->active.view).pixels_to_world(px, py, z);
}

void UiSceneHost::pre_render_writes(
    std::string_view panel_id,
    const std::vector<caliper_ui::UiStateWrite>& state_writes,
    const std::optional<caliper_ui::UiPickWrite>& pick_write,
    const std::vector<caliper_ui::UiCursorWrite>& cursor_writes) {
    if (impl_->pre_render_writes_hook)
        impl_->pre_render_writes_hook(std::string(panel_id), state_writes, pick_write, cursor_writes);
}

void UiSceneHost::set_next_suppress_left_drag(bool suppress) {
    impl_->next_suppress_left_drag = suppress;
}

void UiSceneHost::suppress_left_drag_camera() {
    if (!impl_->active.open || !impl_->active.entry)
        return;
    Impl::ViewportEntry& vp = *impl_->active.entry;
    vp.gesture_captured_this_frame = true;
    if (vp.drag_down && vp.drag_button == 0) {
        if (impl_->active_view() && vp.press.down) {
            const float rect_h = std::max(1.0f, impl_->active.rmax.y - impl_->active.rmin.y);
            ScenePress press_view{*impl_->active.view, rect_h, false};
            press_view.restore(vp.press.base);
        }
        vp.drag_down = false;
        vp.press = {};
    }
}

void UiSceneHost::stage_region_gesture(const caliper_ui::UiRegionGesture& gesture) {
    if (!impl_->active.open || !impl_->active.entry)
        return;
    impl_->active.entry->last_region_gesture = gesture;
    if (gesture.active || gesture.released || gesture.cancelled)
        impl_->active.entry->gesture_captured_this_frame = true;
}

std::shared_ptr<const void> UiSceneHost::take_viewport_texture_lease() {
    return std::exchange(impl_->viewport_texture_lease, {});
}

void UiSceneHost::pre_render_writes_ex(
    std::string_view panel_id,
    const std::vector<caliper_ui::UiStateWrite>& state_writes,
    const std::vector<caliper_ui::UiPickWrite>& pick_writes,
    const std::vector<caliper_ui::UiHoverWrite>& hover_writes,
    const std::vector<caliper_ui::UiCursorWrite>& cursor_writes) {
    if (impl_->pre_render_writes_ex_hook) {
        impl_->pre_render_writes_ex_hook(
            std::string(panel_id), state_writes, pick_writes, hover_writes, cursor_writes);
    } else {
        std::optional<caliper_ui::UiPickWrite> last_pick;
        if (!pick_writes.empty())
            last_pick = pick_writes.back();
        pre_render_writes(panel_id, state_writes, last_pick, cursor_writes);
    }
}

caliper_ui::UiSceneInput UiSceneHost::finish_viewport(ImDrawList* dl) {
    caliper_ui::UiSceneInput out;
    if (!impl_->active.open || !impl_->active.entry)
        return out;

    Impl::ViewportEntry& vp = *impl_->active.entry;
    SceneView* view = impl_->active_view();
    if (view && impl_->piece && impl_->active.borrowed)
        impl_->bind_view(*view);
    const ImVec2 p0 = impl_->active.rmin;
    const ImVec2 p1 = impl_->active.rmax;
    const float rect_w = std::max(1.0f, p1.x - p0.x);
    const float rect_h = std::max(1.0f, p1.y - p0.y);
    const caliper_ui::UiCanvasInput canvas_inp = impl_->active.canvas_input;

    out.canvas = canvas_inp;
    bool used_gpu_pick = false;

    if (view) {
        if (!impl_->active.borrowed)
            vp.marks.clear_stale(*view);

        if (impl_->before_draw_hook)
            impl_->before_draw_hook();

        // Update program pointer prelude in physical pixels.
        const uint32_t pw = static_cast<uint32_t>(impl_->active.want_w);
        const uint32_t ph = static_cast<uint32_t>(impl_->active.want_h);
        const std::uint32_t buttons =
            (canvas_inp.down.left ? 1u : 0u) |
            (canvas_inp.down.right ? 2u : 0u) |
            (canvas_inp.down.middle ? 4u : 0u);
        view->set_pointer(
            canvas_inp.x * static_cast<float>(pw) / rect_w,
            canvas_inp.y * static_cast<float>(ph) / rect_h,
            canvas_inp.hovered ? buttons : 0u,
            canvas_inp.hovered);

#if defined(CALIPER_HAVE_DRAW)
        ensure_key_masks();
        if (key_masks() && &view->backend() == impl_->gfx) {
            const auto runtimes = view->draw_runtimes();
            used_gpu_pick = !vp.marks.parts().empty() || std::any_of(runtimes.begin(), runtimes.end(),
                [](const auto* runtime) { return runtime->uses_key_mask(); });
            const auto numeric = [](const caliper_ui::UiPickKey& key) {
                const auto value = key.as_int();
                return value && *value >= 0 && *value < caliper_pick::kMaskKeysMax;
            };
            for (const auto& [key, part] : vp.marks.parts())
                if ((part.single_key && !numeric(*part.single_key)) ||
                    std::any_of(part.keys.begin(), part.keys.end(), [&](const auto& k) { return !numeric(k); }))
                    used_gpu_pick = false;
            impl_->mask_state.poll();
            std::map<std::pair<std::string, int>, SceneView::PickBinding> bindings;
            for (const auto& [key, part] : vp.marks.parts()) {
                SceneView::PickBinding binding;
                binding.space = part.key_space;
                binding.highlight = part.auto_highlight;
                binding.selectable = part.selectable;
                const auto count = part.is_lines ? (part.strip ? (part.count ? part.count - 1 : 0) : part.count / 2) : part.count;
                if (!part.keys.empty() || part.single_key || part.is_lines) {
                    binding.keys.reserve(count);
                    for (std::size_t i = 0; i < count; ++i) {
                        const auto row = part.is_lines && !part.is_segment_keyed() && !part.strip ? 2 * i : i;
                        const auto value = part.key_for(row).as_int();
                        binding.keys.push_back(value && *value >= 0 && *value < caliper_pick::kMaskKeysMax
                            ? std::uint32_t(*value) : caliper_pick::kNoKey);
                        if (part.is_lines && !part.is_segment_keyed() && !part.single_key) {
                            const auto end = part.key_for(row + 1).as_int();
                            binding.secondary_keys.push_back(end && *end >= 0 && *end < caliper_pick::kMaskKeysMax
                                ? std::uint32_t(*end) : caliper_pick::kNoKey);
                        }
                    }
                }
                bindings.emplace(std::make_pair(key.path, int(part.is_lines ? caliper_scene::Primitive::Lines : caliper_scene::Primitive::Points)), std::move(binding));
            }
            view->set_key_masks(used_gpu_pick ? key_masks() : nullptr);
            view->set_pick_bindings(std::move(bindings), impl_->active.opts.key_space,
                sternbild::col::focus,
                impl_->active.look.accent ? impl_->active.look.accent : sternbild::col::bronze);
            std::uint32_t kind = 0;
            std::array<float, 4> bounds{};
            std::vector<std::array<float, 2>> polygon;
            std::string space;
            std::uint64_t seq = 0;
            if (vp.last_region_gesture) {
                const auto& gesture = *vp.last_region_gesture;
                kind = gesture.kind == caliper_ui::UiRegionGestureKind::Brush ? 1 :
                       gesture.kind == caliper_ui::UiRegionGestureKind::Lasso ? 2 :
                       gesture.kind == caliper_ui::UiRegionGestureKind::Clear ? 3 : 0;
                const float sx = float(pw) / rect_w, sy = float(ph) / rect_h;
                bounds = {gesture.x0 * sx, gesture.y0 * sy, gesture.x1 * sx, gesture.y1 * sy};
                for (const auto& point : gesture.vertices) polygon.push_back({point.first * sx, point.second * sy});
                space = gesture.space.value_or("");
                seq = gesture.seq;
            }
            view->set_gpu_pick_input(canvas_inp.hovered && !vp.gesture_captured_this_frame,
                canvas_inp.clicked.left && !vp.gesture_captured_this_frame, kind, bounds, std::move(polygon), std::move(space), seq);
        }
#endif
        const std::uint32_t clear =
            (impl_->active.look.deep ? impl_->active.look.deep : sternbild::col::deep) | 0xff000000u;
        const float scale = impl_->pixel_scale > 0.0f ? impl_->pixel_scale : 1.0f;
        std::string why;
        const auto uploads_before = view->resource_uploads();
        if (!view->render(pw, ph, scale, clear, &why) && !why.empty())
            view->note(why);
        impl_->panel_gpu_work |= view->resource_uploads() != uploads_before && view->backend().uploads_pending();

        if (view->waiting_for_frame()) {
            out.waiting = true;
            if (dl) caliper_ui::draw_scene_wait(dl, p0, p1, impl_->active.look, view->compiling());
            vp.marks.release_sources();
            impl_->close_viewport();
            return out;
        }
        impl_->viewport_texture_lease = view->retain_color_target();

#if defined(CALIPER_HAVE_DRAW)
        impl_->mask_state.flush([&] {
            // A later viewport can mutate a mask that an earlier viewport already drew.
            impl_->refresh_key_colors();
            view->refresh_key_colors();
        });
#endif
        const bool used_immediate_pick = !used_gpu_pick &&
            vp.picks.try_immediate_staged_pick(*view, impl_->pick_viewport(vp), canvas_inp);

        if (dl) {
            if (!draw_scene_image(*view, *dl, p0, p1)) {
                const ImU32 bg = impl_->active.look.deep ? impl_->active.look.deep : sternbild::col::deep;
                dl->AddRectFilled(p0, p1, bg);
            }
            if (!used_gpu_pick)
                impl_->draw_staged_key_highlights(
                    dl, vp, *view, p0, p1, impl_->active.look, vp.picks.hover(), vp.picks.click());
            draw_viewport_overlays(dl, *view, p0, p1, impl_->active.opts, impl_->active.look, &vp.label_positions);
        }

        if (!used_immediate_pick && !vp.gesture_captured_this_frame)
            vp.picks.request_gpu_pick(*view, impl_->pick_viewport(vp), canvas_inp);

        vp.marks.release_sources();
        vp.picks.deliver(out, used_gpu_pick);
    } else if (dl) {
        const ImU32 bg = impl_->active.look.deep ? impl_->active.look.deep : sternbild::col::deep;
        const ImU32 rule = impl_->active.look.rule_faint ? impl_->active.look.rule_faint : sternbild::col::rule_faint;
        dl->AddRectFilled(p0, p1, bg);
        // Dear ImGui 1.92.8+ AddRect signature: (p_min, p_max, col, rounding, thickness, flags).
        dl->AddRect(p0, p1, rule, 0.0f, 1.0f, ImDrawFlags_None);
    }

    impl_->close_viewport();
    return out;
}

void UiSceneHost::abort_viewport() {
    if (impl_->active.open && impl_->active.entry) {
        Impl::ViewportEntry& vp = *impl_->active.entry;
        vp.gesture_captured_this_frame = false;
        if (vp.last_region_gesture.has_value() && vp.last_region_gesture->active)
            vp.last_region_gesture.reset();
        vp.marks.release_sources();
    }
    impl_->next_suppress_left_drag = false;
    impl_->close_viewport();
}

}  // namespace caliper_live_views
