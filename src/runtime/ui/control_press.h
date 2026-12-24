// A frame-thread control activation. The driver owns the request until the
// draw ends. A missing or disabled control leaves the request unanswered.
#pragma once

#include <imgui.h>
#include <imgui_internal.h>

#include <string>
#include <string_view>
#include <utility>

namespace caliper_ui {

class ControlPress {
public:
    ~ControlPress() { finish(); }

    void offer(std::string name) {
        if (pending_) return;
        context_ = ImGui::GetCurrentContext();
        name_ = std::move(name);
        pending_ = this;
    }

    // A synchronous panel can enter its own ImGui context on this thread.
    class Context {
    public:
        explicit Context(ImGuiContext* parent) {
            if (pending_ && pending_->context_ == parent)
                previous_ = std::exchange(pending_->context_, ImGui::GetCurrentContext());
        }
        ~Context() {
            if (previous_) pending_->context_ = previous_;
        }
    private:
        ImGuiContext* previous_ = nullptr;
    };

    bool finish() {
        if (pending_ != this) return false;
        pending_ = nullptr;
        return std::exchange(accepted_, false);
    }

    // A command callback can claim the accepted name once during the draw.
    // Keep the acceptance for finish() when the driver advances the script.
    bool take_accepted(std::string_view name) {
        if (pending_ != this || !accepted_ || name_.empty() || name_ != name) return false;
        name_.clear();
        return true;
    }

    // A piece draws in a private context. Pass the name with its draw
    // request and acknowledge only the frame that publishes the edit.
    static std::string panel_request(const std::string& panel) {
        if (!pending_ || pending_->accepted_ || pending_->name_.rfind("ui:" + panel + ":", 0) != 0) return {};
        return requested(pending_->name_) ? pending_->name_ : std::string{};
    }

    static void acknowledge(const std::string& name) {
        if (pending_ && !name.empty() && pending_->name_ == name) pending_->accepted_ = true;
    }

    static bool requested(std::string_view name) {
        if (!pending_ || pending_->accepted_ || pending_->context_ != ImGui::GetCurrentContext() ||
            pending_->name_ != name) return false;
        auto* window = ImGui::GetCurrentWindowRead();
        return !window->SkipItems && !window->Hidden && !(pending_->context_->CurrentItemFlags & ImGuiItemFlags_Disabled)
            && ImGui::IsWindowContentHoverable(window);
    }

    // A logical control with its own hit test supplies the enabled state.
    static bool take(std::string_view name, bool enabled = true) {
        if (!enabled || !requested(name)) return false;
        // Leaving an editor commits its value on deactivation. Let the
        // field report that edit before an action such as Save consumes it.
        auto& g = *pending_->context_;
        if (g.ActiveId && g.ActiveId == g.InputTextState.ID) {
            ImGui::ClearActiveID();
            return false;
        }
        pending_->accepted_ = true;
        return true;
    }

    // ImGui edits fields, toggles checkboxes and opens combos inside the
    // widget. Supply NavUpdate's activation IDs only during that submission.
    // ActivateItemByID would leave the ID armed for a different draw.
    template<class Draw>
    static bool item(std::string_view name, const char* label, Draw draw, bool enabled = true) {
        if (!enabled || !requested(name)) return draw(label);
        auto& g = *pending_->context_;
        const ImGuiID id = ImGui::GetID(label);
        const auto activate = std::exchange(g.NavActivateId, id);
        const auto down = std::exchange(g.NavActivateDownId, id);
        const auto pressed = std::exchange(g.NavActivatePressedId, id);
        const auto flags = std::exchange(g.NavActivateFlags, ImGuiActivateFlags_None);
        const auto source = std::exchange(g.NavInputSource, ImGuiInputSource_Keyboard);
        const bool result = draw(label);
        g.NavInputSource = source;
        g.NavActivateFlags = flags;
        g.NavActivatePressedId = pressed;
        g.NavActivateDownId = down;
        g.NavActivateId = activate;
        pending_->accepted_ = result || g.ActiveId == id;
        return result;
    }

private:
    // The frame thread can switch ImGui contexts. Only the requesting
    // context may consume the name, and only one control can consume it.
    static inline thread_local ControlPress* pending_ = nullptr;
    ImGuiContext* context_ = nullptr;
    std::string name_;
    bool accepted_ = false;
};

// Buttons report a press to their caller. Keep the caller's command path
// for every input source, including buttons with an additional enable rule.
inline bool pressed(std::string_view name, bool native, bool enabled = true) {
    return ControlPress::take(name, enabled && ImGui::IsItemVisible() &&
                             !(ImGui::GetItemFlags() & ImGuiItemFlags_Disabled)) || native;
}

}  // namespace caliper_ui
