// A frame-thread control activation. The driver owns the request until the
// draw ends. A draw that did not take the request says which controls it has
// and what holds each of them back. From two such draws, answer() decides if
// the app can still bring the control.
#pragma once

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui {

// Work of the app that can still change the controls of the page.
struct OpenWork {
    std::string name;
    bool drawn_only = false;   // it holds back a control that the page draws, and it brings no new one
};

class ControlPress {
public:
    // What one complete draw means for an open press.
    struct Answer {
        bool pressed = false;
        std::string error;   // the app is at rest, and the page does not offer the control
        std::string log;     // the press waits for work that it did not name yet
    };

    ~ControlPress() { finish(); }

    void offer(std::string name) {
        if (pending_) return;
        controls_.clear();
        edit_left_ = false;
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

    // The one rule for the end of a press, for each script driver. Call it after a complete draw, with the page of
    // that draw and the open work of the app after it. The app is at rest when it has no open work, ImGui holds no
    // input, and the draw shows the page, the controls and the work of the draw before it. A control that such a page
    // does not offer cannot come any more, thus the press fails. The rule reads no clock and counts no frames.
    Answer answer(std::string page, const std::vector<OpenWork>& work) {
        if (pending_ != this) return {};
        if (finish()) {
            last_.reset();
            logged_.clear();
            return {true, {}, {}};
        }
        Draw now{std::move(page), std::exchange(controls_, {}), {}};
        const auto control = now.controls.find(name_);
        const bool held = control != now.controls.end() && !control->second.empty();
        for (const auto& item : work)
            if (held || !item.drawn_only) now.work.insert(item.name);
        // The worker of a panel draws these controls and answers with the frame that it publishes.
        if (name_.rfind("ui:", 0) == 0) now.work.insert("the panel " + name_.substr(3, name_.find(':', 3) - 3));
        const auto& popups = context_->OpenPopupStack;
        if (std::any_of(popups.begin(), popups.end(), [](const auto& p) { return !p.Window || p.Window->Hidden; }))
            now.work.insert("the first draw of a popup");
        if (edit_left_ || !context_->InputEventsQueue.empty()) now.work.insert("the input of the script");
        Answer answer;
        if (!now.work.empty()) {
            const std::string names = joined(now.work);
            if (logged_.insert(names).second) answer.log = "press " + name_ + ": waits for " + names;
        } else if (last_ && *last_ == now) {
            answer.error = "press " + name_ + ": " + refusal(now, held ? control->second : std::string());
        }
        last_ = std::move(now);
        return answer;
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

    // Each named control of the page asks this in each draw. An open press records the answer.
    static bool requested(std::string_view name, bool enabled = true, bool visible = true) {
        if (!pending_ || pending_->accepted_ || pending_->context_ != ImGui::GetCurrentContext() || name.empty())
            return false;
        auto* window = ImGui::GetCurrentWindowRead();
        const char* held = window->SkipItems || window->Hidden ? "is in a window that ImGui does not show"
            : !enabled || (pending_->context_->CurrentItemFlags & ImGuiItemFlags_Disabled) ? "is disabled"
            : !visible ? "is outside the visible area"
            : !ImGui::IsWindowContentHoverable(window) ? "is behind another window" : "";
        // A page can draw one name twice. The control that takes a press speaks for both.
        const auto [it, first] = pending_->controls_.try_emplace(std::string(name), held);
        if (!first && !*held) it->second.clear();
        return !*held && pending_->name_ == name;
    }

    // A logical control with its own hit test supplies the enabled state.
    static bool take(std::string_view name, bool enabled = true, bool visible = true) {
        if (!requested(name, enabled, visible)) return false;
        // Leaving an editor commits its value on deactivation. Let the
        // field report that edit before an action such as Save consumes it.
        auto& g = *pending_->context_;
        if (g.ActiveId && g.ActiveId == g.InputTextState.ID) {
            ImGui::ClearActiveID();
            pending_->edit_left_ = true;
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
        if (!requested(name, enabled)) return draw(label);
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
    // What a draw says about the page. An empty text is a control that takes a press.
    struct Draw {
        std::string page;
        std::map<std::string, std::string, std::less<>> controls;
        std::set<std::string> work;
        bool operator==(const Draw& other) const {
            return page == other.page && controls == other.controls && work == other.work;
        }
    };

    static std::string joined(const std::set<std::string>& names) {
        std::string text;
        for (const auto& name : names) text += (text.empty() ? "" : ", ") + name;
        return text;
    }

    std::string refusal(const Draw& draw, const std::string& held) const {
        if (!held.empty()) return "the control " + held + ", and the app has no open work";
        if (draw.controls.count(name_)) return "the control did not take the press, and the app has no open work";
        std::set<std::string> names;
        for (const auto& [name, _] : draw.controls) names.insert(name);
        return "the " + draw.page + " page has no such control, and the app has no open work. It has " +
               (names.empty() ? std::string("no named control") : joined(names));
    }

    // The frame thread can switch ImGui contexts. Only the requesting
    // context may consume the name, and only one control can consume it.
    static inline thread_local ControlPress* pending_ = nullptr;
    ImGuiContext* context_ = nullptr;
    std::string name_;
    bool accepted_ = false;
    bool edit_left_ = false;   // this draw closed the active text field, and the next one takes the press
    std::map<std::string, std::string, std::less<>> controls_;
    std::optional<Draw> last_;
    std::set<std::string> logged_;
};

// Buttons report a press to their caller. Keep the caller's command path
// for every input source, including buttons with an additional enable rule.
inline bool pressed(std::string_view name, bool native, bool enabled = true) {
    return ControlPress::take(name, enabled && !(ImGui::GetItemFlags() & ImGuiItemFlags_Disabled),
                              ImGui::IsItemVisible()) || native;
}

}  // namespace caliper_ui
