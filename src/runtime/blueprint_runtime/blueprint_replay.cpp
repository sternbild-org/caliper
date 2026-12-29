// Gesture replay checks the effect of inputs on an isolated blueprint runtime.
#include "runtime/blueprint_runtime/blueprint_replay.h"
#include "core/command_keys.gen.h"

#include "core/session/events.h"
#include "core/session/history.h"
#include "core/session/values.h"
#include "core/stores/export_service.h"
#include "runtime/blueprint_runtime/blueprint_check_result.h"
#include "runtime/blueprint_runtime/blueprint_link_deps.h"
#include "runtime/blueprint_runtime/blueprint_live_host.h"
#include "runtime/blueprint_runtime/blueprint_offscreen_canvas.h"
#include "runtime/blueprint_runtime/blueprint_replay_source.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <set>

namespace caliper_host {

namespace cmd = caliper_builder::cmd;

namespace blueprint = caliper_builder::blueprint;

ImGuiKey parse_gesture_key(std::string_view name) {
    if (name.empty()) return ImGuiKey_None;
    if (name == " ") return ImGuiKey_Space;
    std::string low;
    low.reserve(name.size());
    for (unsigned char c : name) low.push_back(static_cast<char>(std::tolower(c)));
    if (low.size() == 1) {
        const char c = low[0];
        if (c >= 'a' && c <= 'z') return static_cast<ImGuiKey>(ImGuiKey_A + (c - 'a'));
        if (c >= '0' && c <= '9') return static_cast<ImGuiKey>(ImGuiKey_0 + (c - '0'));
        if (c == '-') return ImGuiKey_Minus;
        if (c == '=') return ImGuiKey_Equal;
        if (c == '.') return ImGuiKey_Period;
        if (c == ',') return ImGuiKey_Comma;
        if (c == '/') return ImGuiKey_Slash;
        if (c == '[') return ImGuiKey_LeftBracket;
        if (c == ']') return ImGuiKey_RightBracket;
    }
    if (low == "escape" || low == "esc") return ImGuiKey_Escape;
    if (low == "space") return ImGuiKey_Space;
    if (low == "leftarrow" || low == "left") return ImGuiKey_LeftArrow;
    if (low == "rightarrow" || low == "right") return ImGuiKey_RightArrow;
    if (low == "uparrow" || low == "up") return ImGuiKey_UpArrow;
    if (low == "downarrow" || low == "down") return ImGuiKey_DownArrow;
    if (low == "return" || low == "enter") return ImGuiKey_Enter;
    if (low == "tab") return ImGuiKey_Tab;
    if (low == "backspace") return ImGuiKey_Backspace;
    if (low == "delete" || low == "del") return ImGuiKey_Delete;
    if (low == "home") return ImGuiKey_Home;
    if (low == "end") return ImGuiKey_End;
    if (low == "pageup") return ImGuiKey_PageUp;
    if (low == "pagedown") return ImGuiKey_PageDown;
    return ImGuiKey_None;
}

namespace {

bool rect_pixels_changed(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, int img_w, int img_h,
                         const ImRect& rect, const std::vector<ImRect>& excluded = {}) {
    const std::size_t expected = static_cast<std::size_t>(img_w) * static_cast<std::size_t>(img_h) * 4u;
    if (a.size() < expected || b.size() < expected) return false;
    const int x0 = std::clamp(static_cast<int>(std::floor(rect.Min.x)), 0, img_w);
    const int y0 = std::clamp(static_cast<int>(std::floor(rect.Min.y)), 0, img_h);
    const int x1 = std::clamp(static_cast<int>(std::ceil(rect.Max.x)), 0, img_w);
    const int y1 = std::clamp(static_cast<int>(std::ceil(rect.Max.y)), 0, img_h);
    if (x1 <= x0 || y1 <= y0) return false;

    int diff_pixels = 0;
    for (int y = y0; y < y1; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(img_w) * 4u;
        for (int x = x0; x < x1; ++x) {
            if (std::any_of(excluded.begin(), excluded.end(), [&](const ImRect& mask) {
                    return mask.Contains(ImVec2(static_cast<float>(x), static_cast<float>(y)));
                })) continue;
            const std::size_t idx = row + static_cast<std::size_t>(x) * 4u;
            const int dr = std::abs(static_cast<int>(a[idx + 0]) - static_cast<int>(b[idx + 0]));
            const int dg = std::abs(static_cast<int>(a[idx + 1]) - static_cast<int>(b[idx + 1]));
            const int db = std::abs(static_cast<int>(a[idx + 2]) - static_cast<int>(b[idx + 2]));
            if (dr > 2 || dg > 2 || db > 2) {
                if (++diff_pixels >= 4) return true;
            }
        }
    }
    return false;
}

}  // namespace

BlueprintReplay::BlueprintReplay(const blueprint::Blueprint& blueprint, const BlueprintLiveHost& host,
                                 const caliper_builder::BlueprintCheckOptions& opts)
    : bp_replay(opts.raw_blueprint ? *opts.raw_blueprint : blueprint), options(opts), sources_(host.sources),
      rv(opts.replay_values.get()), rh(opts.replay_history.get()) {
    if (!rv) {
        if (host.values) {
            owned_values = host.values->clone();
        } else {
            owned_values = std::make_unique<caliper_builder::ValueStore>();
            owned_values->reset(bp_replay);
        }
        rv = owned_values.get();
    }
    if (!rh) {
        if (host.history) {
            owned_history = host.history->copy();
        } else {
            auto fresh = std::make_unique<caliper_builder::StepHistory>();
            fresh->configure(bp_replay);
            owned_history = std::move(fresh);
        }
        rh = owned_history.get();
    }
    if (!options.replay_values && !host.values) {
        rv->set_cursor(rh->cursor());
    }
}

void BlueprintReplay::run(BlueprintOffscreen& canvas, int target_w, int target_h,
                          const std::map<std::string, const caliper_builder::PanelData*>& data_by_panel,
                          const std::string& workspace, const BlueprintRuntime::SceneLayer& open_scene_layer,
                          const ObserveFrame& observe_frame, BlueprintCheckResult& out, std::string& why) {
    ReplayPanelSource replay_src(data_by_panel, options, rv, rh, sources_);
    caliper_builder::EventRing replay_events;
    auto rt = std::make_unique<BlueprintRuntime>(canvas.textures());
    rt->set_isolated(workspace);
    rt->set_instruments(&replay_events, nullptr);
    rt->set_instrument_state(rv, rh);
    rt->set_source(&replay_src);
    if (open_scene_layer) rt->set_scene_layer(open_scene_layer);
    rt->set_blueprint(bp_replay);

    auto teardown_rt = [&] {
        canvas.with_context([&] {
            ImGuiIO& io = ImGui::GetIO();
            io.AddMouseButtonEvent(0, false);
            io.AddMouseButtonEvent(1, false);
            io.AddMouseButtonEvent(2, false);
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            rt.reset();
        });
    };

    std::map<std::string, std::map<std::string, caliper_ui::UiLinkReads>> static_area_reads;
    const auto panel_deps = collect_panel_link_deps(bp_replay, workspace, static_area_reads);

    // Retain reads for live area IDs so cached inputs still define a link.
    // Drop disappeared areas each frame to bound retained metadata.
    std::map<std::string, std::vector<caliper_ui::UiAreaLinkRegion>> replay_areas;
    auto draw_replay = [&](const ImRect& area) {
        // The replay is the host of this runtime, and its copy of the values is all that a control can change.
        // It applies the commands of the last draw first, as the app does. Thus the frame that changes a
        // value is the frame in which the panels that read the value must change.
        for (const auto& command : rt->take_control_commands())
            rt->note_command_result(command.source_panel, command.name,
                                    apply_local_control(command, rv, &replay_events), rt->blueprint_generation());
        rt->draw(area, canvas.look());
        for (const auto& panel : bp_replay.panels) {
            const auto ui = rt->ui_panel_output(panel.id);
            if (!ui) { replay_areas.erase(panel.id); continue; }
            auto current = ui->area_links;
            for (auto& region : current) {
                if (const auto panel_reads = static_area_reads.find(panel.id); panel_reads != static_area_reads.end())
                    if (const auto reads = panel_reads->second.find(region.name); reads != panel_reads->second.end())
                        region.reads.insert(reads->second.begin(), reads->second.end());
                for (const auto& previous : replay_areas[panel.id])
                    if (region.id == previous.id) region.reads.insert(previous.reads.begin(), previous.reads.end());
            }
            replay_areas[panel.id] = std::move(current);
        }
    };

    std::vector<uint8_t> curr_rgba;
    for (int w = 0; w < 3; ++w) {
        auto neutral_in = [w](ImGuiIO& io) {
            if (w == 0) {
                io.ClearInputKeys();
                io.ClearInputMouse();
                for (int b = 0; b < IM_ARRAYSIZE(io.MouseClickedTime); ++b) {
                    io.MouseClickedTime[b] = -100.0;
                }
                io.AddFocusEvent(true);
                io.AddMouseButtonEvent(0, false);
                io.AddMouseButtonEvent(1, false);
                io.AddMouseButtonEvent(2, false);
                io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            }
        };
        if (!canvas.render_step(1.0f / 60.0f, neutral_in, draw_replay, (w == 2) ? &curr_rgba : nullptr, &why)) {
            teardown_rt();
            out.fail("Gesture replay warmup failed: " + why + ".");
            return;
        }
    }

    std::map<std::string, std::vector<std::size_t>> replay_heaps;
    for (const auto& panel : bp_replay.panels)
        if (panel.primitive == blueprint::Primitive::ui)
            replay_heaps[panel.id].push_back(rt->collect_ui_panel_garbage(panel.id));
    int replay_frame_count = 0;

    auto lookup_target_rect = [&](const std::string& id, ImRect* out_rect) -> bool {
        if (id.empty()) return false;
        const auto& links = rt->last_draw_links();
        if (const auto it = links.panel_content_rects.find(id);
            it != links.panel_content_rects.end() && it->second.GetWidth() >= 1.0f && it->second.GetHeight() >= 1.0f) {
            *out_rect = it->second;
            return true;
        }
        if (const auto it = links.panel_rects.find(id);
            it != links.panel_rects.end() && it->second.GetWidth() >= 1.0f && it->second.GetHeight() >= 1.0f) {
            *out_rect = it->second;
            return true;
        }
        if (const auto it = links.control_rects.find(id);
            it != links.control_rects.end() && it->second.GetWidth() >= 1.0f && it->second.GetHeight() >= 1.0f) {
            *out_rect = it->second;
            return true;
        }
        return false;
    };

    auto resolve_point = [&](const caliper_builder::BlueprintGestureStep& st, bool second, float* ox, float* oy) {
        ImRect r;
        const bool has_rect = lookup_target_rect(st.panel, &r);
        if (second) {
            if (st.x2 && st.y2) {
                *ox = static_cast<float>(*st.x2);
                *oy = static_cast<float>(*st.y2);
                return;
            }
            if (has_rect && (st.fx2 || st.fy2)) {
                const float fx =
                    std::clamp(static_cast<float>(st.fx2.value_or(st.fx.value_or(0.5))),
                               cmd::BlueprintCheckGesture::kFx2Minimum, cmd::BlueprintCheckGesture::kFx2Maximum);
                const float fy =
                    std::clamp(static_cast<float>(st.fy2.value_or(st.fy.value_or(0.5))),
                               cmd::BlueprintCheckGesture::kFy2Minimum, cmd::BlueprintCheckGesture::kFy2Maximum);
                *ox = r.Min.x + fx * r.GetWidth();
                *oy = r.Min.y + fy * r.GetHeight();
                return;
            }
        }
        if (st.x && st.y) {
            *ox = static_cast<float>(*st.x);
            *oy = static_cast<float>(*st.y);
            return;
        }
        if (has_rect) {
            const float fx = std::clamp(static_cast<float>(st.fx.value_or(0.5)), cmd::BlueprintCheckGesture::kFxMinimum,
                                        cmd::BlueprintCheckGesture::kFxMaximum);
            const float fy = std::clamp(static_cast<float>(st.fy.value_or(0.5)), cmd::BlueprintCheckGesture::kFyMinimum,
                                        cmd::BlueprintCheckGesture::kFyMaximum);
            *ox = r.Min.x + fx * r.GetWidth();
            *oy = r.Min.y + fy * r.GetHeight();
            return;
        }
        if (pointer_) {
            *ox = pointer_->x;
            *oy = pointer_->y;
            return;
        }
        *ox = static_cast<float>(target_w) * 0.5f;
        *oy = static_cast<float>(target_h) * 0.5f;
    };

    const std::size_t step_count = std::min(options.gestures.size(), caliper_builder::kBlueprintCheckGesturesMax);
    out.begin_replay(step_count);
    for (std::size_t si = 0; si < step_count; ++si) {
        const caliper_builder::BlueprintGestureStep& st = options.gestures[si];
        const float step_dt = std::clamp(static_cast<float>(st.dt), 0.001f, 1.0f);
        const int btn = std::clamp(st.button, 0, 2);
        const std::vector<uint8_t> step_start_rgba = curr_rgba;

        bool step_mutated_links = false;
        bool saw_first_expected_link_frame = false;
        bool first_expected_link_updated = true;
        bool any_expected_link_frame = false;
        bool any_expected_link_updated = false;
        bool any_linked_view_changed_on_mutated_frame = false;
        bool broken_on_single_frame = false;
        std::set<caliper_builder::InputKey> step_mutated_keys;
        std::set<std::string> step_mutated_spaces;
        std::set<std::string> last_broken_siblings;
        std::set<caliper_builder::InputKey> last_broken_keys;
        std::set<std::string> last_broken_spaces;

        auto run_frame = [&](float dt, const std::function<void(ImGuiIO&)>& input) -> bool {
            const auto before_ver = rv->version_snapshot();
            const caliper_builder::CursorState before_cur = rh->cursor();
            const auto before_ks = rt->key_space_channel_versions();
            std::vector<uint8_t> prev_rgba = curr_rgba;
            const auto previous_areas = replay_areas;
            if (!canvas.render_step(dt, input, draw_replay, &curr_rgba, &why)) {
                return false;
            }
            ++replay_frame_count;
            double replay_frame_ms = 0.0;
            for (const blueprint::Panel& p : bp_replay.panels) {
                const auto uo = rt->ui_panel_output(p.id);
                if (uo) {
                    replay_frame_ms += uo->frame_ms;
                    if (replay_frame_count % caliper_ui::limits::kLintHeapSampleFrames == 0) {
                        auto& samples = replay_heaps[p.id];
                        samples.push_back(rt->collect_ui_panel_garbage(p.id));
                        if (samples.size() >= caliper_ui::limits::kLintHeapSamples) {
                            const auto begin = samples.end() - caliper_ui::limits::kLintHeapSamples;
                            if (std::adjacent_find(begin, samples.end(), std::greater_equal<std::size_t>()) == samples.end() &&
                                samples.back() - *begin > caliper_ui::limits::kLintHeapDriftBytes) {
                                out.record_heap_warning(p.id);
                            }
                        }
                    }
                    const double frame_cap = out.record_replay_panel(p.id, *uo);
                    if (uo->partial_frame) return false;
                    if (uo->error.ok() && uo->frame_ms > frame_cap) {
                        observe_frame(p.id, uo->frame_ms, frame_cap);
                    }
                }
            }
            out.record_replay_frame(replay_frame_ms);
            const auto after_ver = rv->version_snapshot();
            const caliper_builder::CursorState after_cur = rh->cursor();
            const auto after_ks = rt->key_space_channel_versions();
            const auto mutated = diff_mutated_inputs(before_ver, after_ver, before_cur, after_cur);
            std::set<std::string> mutated_hover_spaces;
            std::set<std::string> mutated_selection_spaces;
            std::set<std::string> mutated_spaces;
            for (const auto& [sp, v] : after_ks) {
                const auto it = before_ks.find(sp);
                const std::uint64_t prev_hov = (it != before_ks.end()) ? it->second.hover_version : 0;
                const std::uint64_t prev_sel = (it != before_ks.end()) ? it->second.selection_version : 0;
                if (v.hover_version != prev_hov) {
                    mutated_hover_spaces.insert(sp);
                    mutated_spaces.insert(sp);
                }
                if (v.selection_version != prev_sel) {
                    mutated_selection_spaces.insert(sp);
                    mutated_spaces.insert(sp);
                }
            }
            for (const auto& [sp, v] : before_ks) {
                if (after_ks.find(sp) == after_ks.end()) {
                    if (v.hover_version > 0) {
                        mutated_hover_spaces.insert(sp);
                        mutated_spaces.insert(sp);
                    }
                    if (v.selection_version > 0) {
                        mutated_selection_spaces.insert(sp);
                        mutated_spaces.insert(sp);
                    }
                }
            }
            if (!mutated.empty() || !mutated_spaces.empty()) {
                step_mutated_links = true;
                step_mutated_keys.insert(mutated.begin(), mutated.end());
                step_mutated_spaces.insert(mutated_spaces.begin(), mutated_spaces.end());
                const auto& links = rt->last_draw_links();

                std::set<std::string> frame_writers;
                for (const std::string& w : links.ui_writers) frame_writers.insert(w);
                for (const std::string& w : links.control_writers) frame_writers.insert(w);
                for (const caliper_builder::InputKey& k : mutated) {
                    if (k.kind == caliper_builder::InputKey::Kind::selection && !k.id.empty()) {
                        frame_writers.insert(k.id);
                    }
                }

                std::set<std::string> frame_changed;
                for (const auto& [pid, prect] : links.panel_rects) {
                    if (rect_pixels_changed(prev_rgba, curr_rgba, target_w, target_h, prect)) {
                        frame_changed.insert(pid);
                        if (!frame_writers.count(pid)) {
                            any_linked_view_changed_on_mutated_frame = true;
                        }
                    }
                }

                std::set<std::string> expected_siblings;
                for (const auto& [pid, prect] : links.panel_rects) {
                    if (frame_writers.count(pid)) continue;
                    const auto dep_it = panel_deps.find(pid);
                    if (dep_it != panel_deps.end() &&
                        panel_depends_on_mutated(
                            dep_it->second, mutated, mutated_hover_spaces, mutated_selection_spaces,
                            frame_writers)) {
                        expected_siblings.insert(pid);
                    }
                }

                if (!expected_siblings.empty()) {
                    any_expected_link_frame = true;
                    bool updated = false;
                    for (const std::string& sib : expected_siblings) {
                        if (frame_changed.count(sib)) {
                            updated = true;
                            break;
                        }
                    }
                    if (!saw_first_expected_link_frame) {
                        saw_first_expected_link_frame = true;
                        first_expected_link_updated = updated;
                    }
                    if (updated) {
                        any_expected_link_updated = true;
                    } else {
                        last_broken_siblings = expected_siblings;
                        last_broken_keys = mutated;
                        last_broken_spaces = mutated_spaces;
                        if (st.op != "drag") broken_on_single_frame = true;
                    }
                }
                if (st.expect_linked_change) {
                    // An explicit link assertion can target areas within one panel.
                    // Exclude each writer's current and previous rectangle,
                    // including nested control regions.
                    // A moving handle alone must never certify a companion view.
                    for (const auto& [pid, areas] : replay_areas) {
                        auto region_rect = [](const caliper_ui::UiAreaLinkRegion& area) {
                            return ImRect(ImVec2(area.rect[0], area.rect[1]), ImVec2(area.rect[2], area.rect[3]));
                        };
                        std::set<std::string> writer_ids;
                        for (const auto& area : areas)
                            if (area.writes_links) writer_ids.insert(area.id);
                        for (const auto& area : areas) {
                            if (area.writes_links) continue;
                            const auto deps = area_link_deps(bp_replay, pid, area.reads);
                            if (!panel_depends_on_mutated(deps, mutated, mutated_hover_spaces,
                                                          mutated_selection_spaces, frame_writers)) continue;
                            // Background writers do not occlude a higher inset.
                            // A nested control still masks pixels inside its parent.
                            std::vector<ImRect> writer_rects;
                            for (const auto& writer : areas)
                                if (writer.writes_links && writer.stack_order > area.stack_order)
                                    writer_rects.push_back(region_rect(writer));
                            if (const auto old = previous_areas.find(pid); old != previous_areas.end()) {
                                const auto old_reader = std::find_if(old->second.begin(), old->second.end(),
                                    [&](const auto& previous) { return previous.id == area.id; });
                                const auto& reader_order = old_reader == old->second.end() ? area.stack_order : old_reader->stack_order;
                                for (const auto& writer : old->second)
                                    if ((writer.writes_links || writer_ids.count(writer.id)) && writer.stack_order > reader_order)
                                        writer_rects.push_back(region_rect(writer));
                            }
                            const bool updated = rect_pixels_changed(prev_rgba, curr_rgba, target_w, target_h,
                                                                     region_rect(area), writer_rects);
                            any_expected_link_frame = true;
                            if (!saw_first_expected_link_frame) {
                                saw_first_expected_link_frame = true;
                                first_expected_link_updated = updated;
                            }
                            if (updated) {
                                any_expected_link_updated = true;
                                any_linked_view_changed_on_mutated_frame = true;
                            } else {
                                // A later update or another area cannot erase this failure.
                                broken_on_single_frame = true;
                                last_broken_siblings.insert(pid + "/area." + area.id);
                                last_broken_keys = mutated;
                                last_broken_spaces = mutated_spaces;
                            }
                        }
                    }
                }
            }
            return true;
        };

        auto ensure_hover = [&](float tx, float ty) -> bool {
            if (!pointer_ || std::fabs(tx - pointer_->x) > 0.5f || std::fabs(ty - pointer_->y) > 0.5f) {
                if (!run_frame(step_dt, [tx, ty](ImGuiIO& io) { io.AddMousePosEvent(tx, ty); })) return false;
                pointer_ = ImVec2(tx, ty);
            }
            return true;
        };

        auto drain_scene_picks = [&]() -> bool {
            for (int extra = 0; extra < 3 && rt->has_pending_scene_pick(); ++extra) {
                if (!run_frame(step_dt, nullptr)) return false;
            }
            return true;
        };

        auto all_ui_panels_settled = [&]() -> bool {
            for (const blueprint::Panel& p : bp_replay.panels) {
                if (p.primitive != blueprint::Primitive::ui) continue;
                const auto uo = rt->ui_panel_output(p.id);
                if (uo && (!uo->anim_settled || uo->loading)) return false;
            }
            return true;
        };

        bool ok_step = true;
        if (st.op == "move") {
            float tx = 0.0f, ty = 0.0f;
            resolve_point(st, false, &tx, &ty);
            ok_step = run_frame(step_dt, [tx, ty](ImGuiIO& io) { io.AddMousePosEvent(tx, ty); });
            pointer_ = ImVec2(tx, ty);
        } else if (st.op == "down") {
            float tx = 0.0f, ty = 0.0f;
            resolve_point(st, false, &tx, &ty);
            ok_step = ensure_hover(tx, ty) &&
                      run_frame(step_dt, [btn](ImGuiIO& io) { io.AddMouseButtonEvent(btn, true); });
        } else if (st.op == "up") {
            if ((st.x && st.y) || !st.panel.empty()) {
                float tx = 0.0f, ty = 0.0f;
                resolve_point(st, false, &tx, &ty);
                ok_step = ensure_hover(tx, ty);
            }
            if (ok_step) {
                ok_step = run_frame(step_dt, [btn](ImGuiIO& io) { io.AddMouseButtonEvent(btn, false); }) &&
                          drain_scene_picks();
            }
        } else if (st.op == "click") {
            float tx = 0.0f, ty = 0.0f;
            resolve_point(st, false, &tx, &ty);
            ok_step = ensure_hover(tx, ty) &&
                      run_frame(step_dt, [btn](ImGuiIO& io) { io.AddMouseButtonEvent(btn, true); }) &&
                      run_frame(step_dt, [btn](ImGuiIO& io) { io.AddMouseButtonEvent(btn, false); }) &&
                      drain_scene_picks();
        } else if (st.op == "drag") {
            float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
            resolve_point(st, false, &x0, &y0);
            resolve_point(st, true, &x1, &y1);
            const int nframes = st.frames > 0
                                    ? std::clamp(st.frames, 1, caliper_builder::kBlueprintCheckGestureDragFramesMax)
                                    : 4;
            ok_step = ensure_hover(x0, y0) &&
                      run_frame(step_dt, [btn](ImGuiIO& io) { io.AddMouseButtonEvent(btn, true); });
            for (int f = 1; ok_step && f <= nframes; ++f) {
                const float t = static_cast<float>(f) / static_cast<float>(nframes);
                const float cx = x0 + (x1 - x0) * t;
                const float cy = y0 + (y1 - y0) * t;
                ok_step = run_frame(step_dt, [cx, cy](ImGuiIO& io) { io.AddMousePosEvent(cx, cy); });
                pointer_ = ImVec2(cx, cy);
            }
            if (ok_step) {
                ok_step = run_frame(step_dt, [btn](ImGuiIO& io) { io.AddMouseButtonEvent(btn, false); }) &&
                          drain_scene_picks();
            }
        } else if (st.op == "wheel") {
            float tx = 0.0f, ty = 0.0f;
            resolve_point(st, false, &tx, &ty);
            const float wx = static_cast<float>(st.wheel_x);
            const float wy = static_cast<float>(st.wheel_y);
            ok_step = ensure_hover(tx, ty) &&
                      run_frame(step_dt, [wx, wy](ImGuiIO& io) { io.AddMouseWheelEvent(wx, wy); });
        } else if (st.op == "key") {
            const ImGuiKey key_code = parse_gesture_key(st.key);
            if (key_code != ImGuiKey_None) {
                ok_step = run_frame(step_dt, [key_code](ImGuiIO& io) { io.AddKeyEvent(key_code, true); }) &&
                          run_frame(step_dt, [key_code](ImGuiIO& io) { io.AddKeyEvent(key_code, false); });
            } else {
                ok_step = run_frame(step_dt, nullptr);
            }
        } else if (st.op == "settle") {
            const int max_frames =
                st.frames > 0
                    ? std::clamp(st.frames, 1, caliper_builder::kBlueprintCheckGestureSettleFramesMax)
                    : caliper_builder::kBlueprintCheckGestureSettleFramesDefault;
            for (int f = 0; ok_step && f < max_frames && (f == 0 || !all_ui_panels_settled()); ++f) {
                ok_step = run_frame(step_dt, nullptr);
            }
        } else {
            // "wait" (or unknown fallback)
            const int nframes = st.frames > 0
                                    ? std::clamp(st.frames, 1, caliper_builder::kBlueprintCheckGestureDragFramesMax)
                                    : 1;
            for (int f = 0; ok_step && f < nframes; ++f) {
                ok_step = run_frame(step_dt, nullptr);
            }
        }

        if (!ok_step) {
            teardown_rt();
            out.fail("Gesture replay step " + std::to_string(si) + " (" + st.op + ") failed: " + why + ".");
            return;
        }

        GestureReplayStepResult step_res;
        step_res.step = static_cast<int>(si);
        step_res.op = st.op;
        step_res.mutated_links = step_mutated_links;
        step_res.anim_settled = all_ui_panels_settled();

        const auto& final_links = rt->last_draw_links();
        for (const blueprint::Panel& p : bp_replay.panels) {
            const auto it = final_links.panel_rects.find(p.id);
            if (it != final_links.panel_rects.end() &&
                rect_pixels_changed(step_start_rgba, curr_rgba, target_w, target_h, it->second)) {
                step_res.changed_panels.push_back(p.id);
            }
        }

        const auto mask_pending = [&] {
            for (const auto& [space, status] : rt->pick_mask_status())
                if (status.version != status.snapshot_version) return true;
            return false;
        };
        // The replay guard bounds an incomplete readback independently of the frame rate.
        constexpr std::uint32_t kPickSnapshotWaitMs = 10000;
        const auto mask_deadline = std::chrono::steady_clock::now() +
            std::chrono::milliseconds(kPickSnapshotWaitMs);
        while (mask_pending() && std::chrono::steady_clock::now() < mask_deadline) {
            if (!run_frame(step_dt, nullptr)) {
                teardown_rt();
                out.fail("GPU selection snapshot could not complete: " + why);
                return;
            }
        }
        if (mask_pending()) {
            out.broken_link(si, "GPU selection snapshot did not complete before the wait deadline.");
        }

        bool linked_ok = true;
        std::string broken_reason;
        if (any_expected_link_frame &&
            (!first_expected_link_updated || !any_expected_link_updated || broken_on_single_frame)) {
            linked_ok = false;
            std::string sibs;
            for (const std::string& sid : last_broken_siblings) {
                if (!sibs.empty()) sibs += ", ";
                sibs += sid;
            }
            broken_reason = "Gesture step " + std::to_string(si) + " (" + st.op + ") mutated " +
                            format_mutated_keys(last_broken_keys, last_broken_spaces) +
                            ", but linked panel or area view(s) [" + sibs +
                            "] did not change rendered pixels on the same frame.";
        } else if (st.expect_linked_change) {
            if (!step_mutated_links) {
                linked_ok = false;
                broken_reason = "Gesture step " + std::to_string(si) + " (" + st.op +
                                ") expected a linked update, but no state, pick, hover, or cursor write occurred.";
            } else if (!any_linked_view_changed_on_mutated_frame) {
                linked_ok = false;
                broken_reason = "Gesture step " + std::to_string(si) + " (" + st.op + ") mutated " +
                                format_mutated_keys(step_mutated_keys, step_mutated_spaces) +
                                ", but no linked panel or area changed rendered pixels on the same frame.";
            }
        }
        step_res.linked_changed = linked_ok;
        if (!linked_ok) out.broken_link(si, broken_reason);

        if (!export_encode_png(curr_rgba.data(), static_cast<uint32_t>(target_w), static_cast<uint32_t>(target_h),
                               &step_res.png)) {
            teardown_rt();
            out.fail("Gesture replay step " + std::to_string(si) + " PNG encoding failed.");
            return;
        }
        out.add_step(std::move(step_res));
    }

    for (const auto& [panel_id, samples] : replay_heaps) {
        if (samples.empty()) continue;
        const auto growth = static_cast<std::int64_t>(rt->collect_ui_panel_garbage(panel_id)) -
                            static_cast<std::int64_t>(samples.front());
        out.record_heap_growth(panel_id, growth);
    }
    teardown_rt();
}

}  // namespace caliper_host
