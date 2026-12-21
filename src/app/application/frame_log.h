// Record frame measurements and replay input.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

#if defined(__APPLE__) && CALIPER_WITH_BUILDER
    // Only the input of an installed replay identifies what this draw used.
    // The worker and the catalog can already contain a different evaluation.
    std::string pen_frame(int width, int height, std::int64_t submit_ns) {
        using nlohmann::json;
        const auto scale = ImGui::GetIO().DisplayFramebufferScale;
        json row = {{"phase", frame_times_.phase}, {"image", frame_times_.image}, {"size", {width, height}},
                    {"scale", {scale.x, scale.y}}, {"input_ns", frame_times_.input_ns}, {"submit_ns", submit_ns},
                    {"cpu_us", frame_times_.cpu_us}, {"events", json::array()}, {"panels", json::object()}};
        for (const ImGuiInputEvent& event : ImGui::GetCurrentContext()->InputEventsTrail) {
            if (event.Type == ImGuiInputEventType_MousePos)
                row["events"].push_back({"move", event.MousePos.PosX, event.MousePos.PosY});
            if (event.Type == ImGuiInputEventType_MouseButton)
                row["events"].push_back({"button", event.MouseButton.Button, event.MouseButton.Down});
        }
        const auto run = session_->run_control()->state();
        row["run_state"] = run.state;
        row["run_step"] = run.step ? json(*run.step) : json();
        if (auto* session = session_->session()) {
            const auto cursor = session->history().cursor();
            row["cursor_live"] = cursor.live;
            row["cursor_step"] = cursor.step;
        }
        const auto* runtime = page_ == AppPage::Blueprint ? blueprint_page_->stroke_runtime() : nullptr;
        const auto* pen = runtime ? runtime->stroke_controller() : nullptr;
        if (!pen) return row.dump();
        row["revision"] = pen->revision();
        row["gesture"] = pen->gesture();
        row["raw"] = pen->pixels();
        const auto waiting = pen->waiting_revision();
        row["waiting"] = waiting ? json(*waiting) : json();
        row["submitted"] = pen->submitted();
        row["displayed"] = pen->displayed_id();
        row["active"] = nullptr;
        if (const auto* command = pen->active_command()) {
            auto& active = row["active"];
            active = {{"id", command->evaluation_id}, {"revision", pen->active_revision()}};
            if (const auto it = command->args.find("expand"); it != command->args.end() && it->contains("occlude"))
                active["square"] = it->at("occlude").value("size", 0);
            const auto values = command->buffers.find("values");
            if (values != command->buffers.end() && values->second && !values->second->empty() &&
                values->second->size() % sizeof(float) == 0) {
                std::vector<float> input(values->second->size() / sizeof(float));
                std::memcpy(input.data(), values->second->data(), values->second->size());
                active["input"] = input;
            }
        }
        const auto path = (pen_dir_ / "pen.f32").string();
        for (const auto& entry : pen->bindings.programs) {
            const auto& id = entry.first;
            const auto* input = runtime->stroke_frame(id);
            if (!input) continue;
            auto& panel = row["panels"][id];
            panel = {{"canvases", json::object()}, {"states", json::object()}, {"slots", json::object()}};
            float rect[4];
            if (blueprint_page_->panel_rect(id, rect)) panel["rect"] = {rect[0], rect[1], rect[2], rect[3]};
            if (const auto out = runtime->ui_panel_output(id))
                for (const auto& widget : out->widgets)
                    if (widget.kind == "canvas") panel["canvases"][widget.label] = widget.rect;
            for (const auto* key : {"selected_layer", "selected_channel", "act_mode", "sort_mode",
                                    "colormap", "target_class", "square_size"})
                if (input->states.contains(key)) panel["states"][key] = input->states.at(key);
            for (const auto& source : input->bound_sources) {
                if (source.slot.rfind("eval_", 0) != 0 || source.state != caliper::SourceState::ready ||
                    source.evaluation_id.empty()) continue;
                auto& slot = panel["slots"][source.slot];
                slot = {{"id", source.evaluation_id}, {"step", source.step ? json(*source.step) : json()}};
                const auto found = input->raw_sources.find(source.slot);
                if (found == input->raw_sources.end()) continue;
                const auto& raw = found->second;
                if (raw.dtype != caliper_ui::UiRawDType::f32 || !raw.data || !raw.byte_len) continue;
                slot["shape"] = raw.shape;
                slot["count"] = raw.byte_len / sizeof(float);
                if (auto offset = frame_log_.sample(path, source.slot, raw.data, raw.byte_len)) slot["offset"] = *offset;
            }
        }
        return row.dump();
    }
#endif

    // CALIPER_FRAME_LOG: the columns of each frame's line (kFrameLogHeader), after the frame is
    // rendered. Times are milliseconds of the monotonic clock; frame_ms is the time since the
    // last frame began, work_ms the time this frame took after its start, wait_ms the live page's
    // wait for its 60 Hz tick (wait names it), poll_ms the time in glfwPollEvents, drawable_ms the
    // renderer's wait for the window's drawable and drawable 0 a frame that got none. moves,
    // buttons, wheel and other count the input events that ImGui handled in this frame, and popup
    // is 1 while a popup is open, which takes the press that would start a drag elsewhere. The
    // panel columns describe the blueprint page's scene panel that holds a drag, else the one under
    // the pointer: whether it holds a drag, whether a pick waits for its readback, its scene
    // view's frame count, whether it redrew since the last line, its programs' frame count, the
    // newest step of the resources they drew, whether its last frame drew the camera it has now,
    // and that camera. The last column gives the scene height in window points.
    // "-" stands for a value that does not apply.
    static constexpr const char* kFrameLogHeader =
        "frame\tt_ms\tframe_ms\twork_ms\twait_ms\twait\tpoll_ms\tdrawable_ms\tdrawable\tpage\tfocused\toccluded\t"
        "moves\tbuttons\twheel\tother\tmouse_x\tmouse_y\tmouse_down\tpopup\tpanel\tpanel_down\tpick_pending\t"
        "scene_frames\tredrew\tprogram_frames\tstep\tdrawn_is_now\tcamera\tsources\tscene_height";

    void log_frame() {
        if (!frame_log_.on()) return;
        // Unattended training can outlast the frame log. For a pen script,
        // count every draw but spend the log's rows only on labeled frames.
        ++frame_no_;
        if (!pen_dir_.empty() && frame_times_.phase.empty()) {
            last_frame_top_ = frame_times_.top;
            return;
        }
        const double end = frame_log_.now_ms();
        const caliper_host::HostRenderer::FrameWaits w = renderer_->frame_waits();
        int moves = 0, buttons = 0, wheel = 0, other = 0;
        for (const ImGuiInputEvent& e : ImGui::GetCurrentContext()->InputEventsTrail) {
            if (e.Type == ImGuiInputEventType_MousePos) ++moves;
            else if (e.Type == ImGuiInputEventType_MouseButton) ++buttons;
            else if (e.Type == ImGuiInputEventType_MouseWheel) ++wheel;
            else ++other;
        }
        const ImGuiIO& io = ImGui::GetIO();
        const unsigned down = (io.MouseDown[0] ? 1u : 0u) | (io.MouseDown[1] ? 2u : 0u) | (io.MouseDown[2] ? 4u : 0u);
        const char* page = page_ == AppPage::Landing    ? "landing"
                           : page_ == AppPage::Instrument ? "instrument"
                           : page_ == AppPage::Live       ? "live"
                                                          : "blueprint";
        char head[512];
        std::snprintf(head, sizeof head,
                      "%llu\t%.3f\t%.3f\t%.3f\t%.3f\t%s\t%.3f\t%.3f\t%d\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%.1f\t%.1f\t%u\t%d",
                      frame_no_, frame_times_.top,
                      last_frame_top_ < 0 ? 0.0 : frame_times_.top - last_frame_top_, end - frame_times_.top,
                      frame_times_.wait_ms, frame_times_.wait, frame_times_.poll_ms, w.drawable_ms,
                      w.drawable ? 1 : 0, page, glfwGetWindowAttrib(window_, GLFW_FOCUSED), w.occluded, moves, buttons,
                      wheel, other, ImGui::IsMousePosValid() ? io.MousePos.x : -1.0f,
                      ImGui::IsMousePosValid() ? io.MousePos.y : -1.0f, down,
                      ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) ? 1 : 0);
        last_frame_top_ = frame_times_.top;
        std::string line = head;
        caliper_host::BlueprintPage::ScenePanelProbe p;
        const std::string panel =
            page_ == AppPage::Blueprint ? blueprint_page_->scene_panel_at(io.MousePos.x, io.MousePos.y) : std::string();
        if (!panel.empty() && blueprint_page_->scene_probe(panel, &p)) {
            const std::string now = p.camera.substr(0, p.camera.find(" target_px"));
            const bool redrew = panel == log_panel_ && p.scene_frames != log_scene_frames_;
            line += "\t" + panel + "\t" + (p.down ? "1" : "0") + "\t" + (p.pick_pending ? "1" : "0") + "\t" +
                    std::to_string(p.scene_frames) + "\t" + (panel == log_panel_ ? (redrew ? "1" : "0") : "-") +
                    "\t" + std::to_string(p.program_frames) + "\t" + std::to_string(p.step) + "\t" +
                    (p.drawn == now ? "1" : "0") + "\t" + p.drawn;
            log_panel_ = panel;
            log_scene_frames_ = p.scene_frames;
        } else {
            line += "\t-\t-\t-\t-\t-\t-\t-\t-\t-";
            log_panel_.clear();
        }
        line += "\t" + (page_ == AppPage::Blueprint ? blueprint_page_->source_frame_json() : "{}");
        line += '\t';
        line += p.rect[3] > 0.0f ? std::to_string(p.rect[3]) : "-";
        if (!pen_dir_.empty()) line += "\t" + frame_times_.pen;
        frame_log_.line(line, !frame_times_.pen.empty());
    }
