#pragma once
// An instrument can share a draw list with the window and with approval marks.
// Record the vertices from the instrument draw. ImGui can reorder indices when
// it merges channels, but the vertices keep their offsets until the next frame.
#include <imgui.h>
#include <imgui_internal.h>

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

    // Call after ImGui assembles the frame. Use its final list order and
    // scissor rectangles. The original draw data still presents the window.
    ImDrawData* compose(const ImDrawData& frame) {
        page_ = frame;
        page_.CmdLists.resize(0);
        page_.CmdListsCount = page_.TotalIdxCount = page_.TotalVtxCount = 0;
        for (const auto* list : frame.CmdLists) {
            auto it = vertices_.find(list);
            if (it == vertices_.end()) continue;
            const auto& visible = it->second;
            auto allowed = [&](unsigned i) { return i < visible.size() && visible[i]; };
            List copy(list->CloneOutput());
            copy->CmdBuffer.resize(0);
            for (const auto& cmd : list->CmdBuffer) {
                if (cmd.UserCallback) continue;
                ImDrawCmd run = cmd;
                run.ElemCount = 0;
                for (unsigned i = cmd.IdxOffset; i + 2 < cmd.IdxOffset + cmd.ElemCount; i += 3) {
                    const auto* triangle = list->IdxBuffer.Data + i;
                    if (allowed(cmd.VtxOffset + triangle[0]) && allowed(cmd.VtxOffset + triangle[1]) &&
                        allowed(cmd.VtxOffset + triangle[2])) {
                        if (!run.ElemCount) run.IdxOffset = i;
                        run.ElemCount += 3;
                    } else if (run.ElemCount) {
                        copy->CmdBuffer.push_back(run);
                        run.ElemCount = 0;
                    }
                }
                if (run.ElemCount) copy->CmdBuffer.push_back(run);
            }
            if (copy->CmdBuffer.empty()) continue;
            page_.TotalIdxCount += copy->IdxBuffer.Size;
            page_.TotalVtxCount += copy->VtxBuffer.Size;
            page_.CmdLists.push_back(copy.get());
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
