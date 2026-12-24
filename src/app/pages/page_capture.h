#pragma once
// An instrument can share a draw list with the window and with approval marks.
// Record the vertices from the instrument draw. ImGui can reorder indices when
// it merges channels, but the vertices keep their offsets until the next frame.
#include "runtime/interface_engine/ui_replay.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <map>
#include <memory>
#include <vector>

namespace caliper_host {

class PageCapture {
public:
    // A nested window overlay suspends the instrument draw.
    class Scope {
    public:
        explicit Scope(PageCapture* capture, bool content = true) : capture_(capture) {
            if (capture_) {
                previous_ = capture_->content_;
                capture_->boundary(content);
            }
        }
        ~Scope() { if (capture_) capture_->boundary(previous_); }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

    private:
        PageCapture* capture_;
        bool previous_ = false;
    };

    std::shared_ptr<caliper_ui::UiReplayCapture> replays;

    // Call after ImGui assembles the frame. Use its final list order and
    // scissor rectangles. The original draw data still presents the window.
    ImDrawData* compose(const ImDrawData& frame) {
        page_ = frame;
        page_.CmdLists.resize(0);
        page_.CmdListsCount = page_.TotalIdxCount = page_.TotalVtxCount = 0;
        // ImGui draws the window around a floating dock group in NewFrame, before each scope. This window
        // has only the frame and the tab bar of the group, thus it belongs to the page with a docked view.
        for (const auto* window : ImGui::GetCurrentContext()->Windows) {
            if (!window->Active || !window->DockIsActive) continue;
            const auto& drawn = vertices_[window->DrawList];
            if (std::find(drawn.begin(), drawn.end(), true) == drawn.end()) continue;
            const auto* group = window->DockNode->HostWindow->DrawList;
            vertices_[group].assign(group->VtxBuffer.Size, true);
        }
        auto add = [&](ImDrawList* list) {
            page_.TotalIdxCount += list->IdxBuffer.Size;
            page_.TotalVtxCount += list->VtxBuffer.Size;
            page_.CmdLists.push_back(list);
        };
        const auto& platform = ImGui::GetPlatformIO();
        for (auto* list : frame.CmdLists) {
            const ImDrawList* source = list;
            if (replays) {
                if (replays->pieces.count(list)) {
                    add(list);
                    continue;
                }
                auto fragment = replays->fragments.find(list);
                if (fragment != replays->fragments.end()) source = fragment->second;
            }
            auto it = vertices_.find(source);
            if (it == vertices_.end()) continue;
            const auto& visible = it->second;
            auto allowed = [&](unsigned i) { return i < visible.size() && visible[i]; };
            List copy(list->CloneOutput());
            copy->CmdBuffer.resize(0);
            bool drawn = false;
            for (const auto& cmd : list->CmdBuffer) {
                if (cmd.UserCallback) {
                    // The filter of an image is a callback. Another callback can draw outside the page.
                    if (caliper_ui::renderer_op(platform, cmd.UserCallback) != caliper_ui::RendererOp::None)
                        copy->CmdBuffer.push_back(cmd);
                    continue;
                }
                ImDrawCmd run = cmd;
                run.ElemCount = 0;
                for (unsigned i = cmd.IdxOffset; i + 2 < cmd.IdxOffset + cmd.ElemCount; i += 3) {
                    const auto* triangle = list->IdxBuffer.Data + i;
                    if (allowed(cmd.VtxOffset + triangle[0]) && allowed(cmd.VtxOffset + triangle[1]) &&
                        allowed(cmd.VtxOffset + triangle[2])) {
                        if (!run.ElemCount) run.IdxOffset = i;
                        run.ElemCount += 3;
                        drawn = true;
                    } else if (run.ElemCount) {
                        copy->CmdBuffer.push_back(run);
                        run.ElemCount = 0;
                    }
                }
                if (run.ElemCount) copy->CmdBuffer.push_back(run);
            }
            if (!drawn) continue;
            add(copy.get());
            lists_.push_back(std::move(copy));
        }
        page_.CmdListsCount = page_.CmdLists.Size;
        return &page_;
    }

private:
    void boundary(bool content) {
        auto mark = [this](const ImDrawList* list) {
            vertices_[list].resize(list->VtxBuffer.Size, content_);
        };
        for (auto* window : ImGui::GetCurrentContext()->Windows)
            if (window->Active) mark(window->DrawList);
        // A process instrument draws its shared texture on the viewport.
        mark(ImGui::GetBackgroundDrawList());
        mark(ImGui::GetForegroundDrawList());
        if (replays) {
            for (const auto* list : replays->controls) mark(list);
            replays->active = content;
        }
        content_ = content;
    }

    struct Delete { void operator()(ImDrawList* list) const { IM_DELETE(list); } };
    using List = std::unique_ptr<ImDrawList, Delete>;
    bool content_ = false;
    std::map<const ImDrawList*, std::vector<bool>> vertices_;
    std::vector<List> lists_;
    ImDrawData page_;
};

}  // namespace caliper_host
