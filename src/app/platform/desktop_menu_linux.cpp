// The main menu reserves window space before the page draws. The page
// retains ownership of the selection, text history and action handlers.
#include "app/platform/desktop_menu.h"
#include "app/platform/desktop_menu_items.h"
#include "app/platform/shortcuts.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace caliper_host {
namespace {
using namespace desktop_menu;

#if CALIPER_WITH_BUILDER
constexpr bool builder = true;
#else
constexpr bool builder = false;
#endif

std::string caption(const Item& item) {
    if (item.modifiers == Modifiers::none) {
        switch (item.action) {
        case open_workspace.action: return shortcuts::kOpenProjectKey;
        case new_instrument.action: return shortcuts::kNewInstrumentKey;
        case attach_run.action: return shortcuts::kAttachSessionKey;
        case live_page.action: return shortcuts::kLivePageKey;
        default: return {};
        }
    }
    return shortcuts::chord(item.label, item.modifiers == Modifiers::primary_shift);
}

struct Focus {
    ImGuiID window = 0;
    ImGuiID field = 0;
    DesktopMenu::Target target;
    std::array<bool, std::size(items)> allowed{};
};

}  // namespace

struct DesktopMenu::Impl {
    Enabled enabled;
    ImGuiID hook = 0;
    std::optional<Focus> focus;
    const Item* pending = nullptr;
    bool restoring = false;

    void draw(DesktopMenu& menu) {
        if (!menu.target || menu.capturing || !ImGui::BeginMainMenuBar()) return;
        auto& ui = *ImGui::GetCurrentContext();
        // BeginMenu replaces both the navigation window and the active ID.
        // Capture the page predicate before the popup counts as an open dialog.
        if (!focus && ui.OpenPopupStack.empty() &&
            ((ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
              ImGui::IsMouseClicked(ImGuiMouseButton_Left)) ||
             ImGui::IsWindowFocused() || ui.NavActivateId)) {
            auto& previous = focus.emplace();
            const auto* field = ImGui::GetInputTextState(ui.ActiveId);
            const auto* window = field ? ui.ActiveIdWindow : ui.NavWindow;
            previous.window = window ? window->ID : 0;
            previous.field = field ? field->ID : 0;
            previous.target = menu.target();
            for_each_item(builder, [&](const Item& item) {
                previous.allowed[&item - items] = enabled(item.action);
            });
        }

        std::string_view group;
        bool open = false;
        // File is the first named group. Keep the application rows at its
        // head, including their separator, since GLFW supplies no such menu.
        for_each_item(builder, [&](const Item& item) {
            const auto name = item.menu.empty() ? open_workspace.menu : item.menu;
            if (group != name) {
                if (open) ImGui::EndMenu();
                group = name;
                open = ImGui::BeginMenu(name.data());
            }
            if (!open) return;
            const bool available = focus && focus->allowed[&item - items];
            if (ImGui::MenuItem(item.title, caption(item).c_str(), false, available))
                pending = &item;
            if (item.separator_after) ImGui::Separator();
        });
        if (open) ImGui::EndMenu();
        ImGui::EndMainMenuBar();
        if (!focus || !ui.OpenPopupStack.empty()) return;
        if (!pending) {
            focus.reset();
            return;
        }
        if (focus->window && !restoring) {
            auto* previous = ImGui::FindWindowByID(focus->window);
            if (previous && previous->WasActive)
                ImGui::FocusWindow(previous, ImGuiFocusRequestFlags_UnlessBelowModal);
        }
    }
};

DesktopMenu::DesktopMenu(GLFWwindow*, Enabled enabled) : impl_(std::make_unique<Impl>()) {
    impl_->enabled = std::move(enabled);
    ImGuiContextHook hook;
    hook.Type = ImGuiContextHookType_NewFramePost;
    hook.UserData = this;
    hook.Callback = [](ImGuiContext*, ImGuiContextHook* hook) {
        auto& menu = *static_cast<DesktopMenu*>(hook->UserData);
        menu.impl_->draw(menu);
    };
    impl_->hook = ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);
}

DesktopMenu::~DesktopMenu() {
    ImGui::RemoveContextHook(ImGui::GetCurrentContext(), impl_->hook);
}

void DesktopMenu::dispatch() {
    auto& state = *impl_;
    if (!state.focus) return;
    auto& ui = *ImGui::GetCurrentContext();
    const auto& events = ui.InputEventsQueue;
    if (state.focus->target != target() || std::any_of(events.begin(), events.end(), [](const auto& e) {
            return e.Type == ImGuiInputEventType_Focus && !e.AppFocused.Focused;
        })) {
        state.focus.reset();
        state.pending = nullptr;
        state.restoring = false;
        return;
    }
    if (!state.pending) return;
    auto& focus = *state.focus;
    const bool valid = ui.OpenPopupStack.empty() &&
        (!focus.window || (ui.NavWindow && ui.NavWindow->Active && ui.NavWindow->ID == focus.window)) &&
        std::all_of(events.begin(), events.end(), [](const auto& e) {
            return e.Type == ImGuiInputEventType_MousePos;
        });
    if (valid && focus.field && !state.restoring && !ui.ActiveId && ImGui::GetInputTextState(focus.field)) {
        // InputText alone restores its state, and only if the same field
        // draws again. It keeps the undo stack when the text still matches.
        ImGui::ActivateItemByID(focus.field);
        ui.NavNextActivateFlags |= ImGuiActivateFlags_TryToPreserveState;
        state.restoring = true;
        return;
    }
    const bool active = focus.field == ui.ActiveId &&
        (!focus.field || (ui.ActiveIdIsAlive == focus.field && ui.ActiveIdWindow &&
                          ui.ActiveIdWindow->ID == focus.window));
    // InputText skips Shortcut on its activation frame. Let the same field
    // register its routes before the next NewFrame assigns the chord.
    if (valid && active && state.restoring && ui.ActiveIdIsJustActivated) return;
    const auto& item = *std::exchange(state.pending, nullptr);
    state.focus.reset();
    state.restoring = false;
    if (!valid || !active || !state.enabled(item.action)) return;
    if (caption(item).empty()) {
        unbound(item.action);
        return;
    }
    // Keep the press and release on ImGui's normal input path. A physical
    // chord already in progress belongs to the user.
    if (ui.IO.KeyMods || ImGui::IsKeyDown(item.key)) return;
    const bool shift = item.modifiers == Modifiers::primary_shift;
    if (item.modifiers != Modifiers::none) ui.IO.AddKeyEvent(ImGuiMod_Ctrl, true);
    if (shift) ui.IO.AddKeyEvent(ImGuiMod_Shift, true);
    ui.IO.AddKeyEvent(item.key, true);
    ui.IO.AddKeyEvent(item.key, false);
    if (shift) ui.IO.AddKeyEvent(ImGuiMod_Shift, false);
    if (item.modifiers != Modifiers::none) ui.IO.AddKeyEvent(ImGuiMod_Ctrl, false);
}
}  // namespace caliper_host
