// The frame thread and shortcut captions read the same immutable menu.
// Rows follow display order. An empty menu extends the application menu.
#pragma once

#include "app/platform/desktop_menu.h"

#include <imgui.h>

#include <array>
#include <string_view>

namespace caliper_host::desktop_menu {

using Action = DesktopMenu::Action;
enum class Modifiers { none, primary, primary_shift };

struct Item {
    Action action;
    std::string_view menu;
    const char* title;
    ImGuiKey key;
    const char* label;
    Modifiers modifiers;
    bool builder_only = false;
    bool separator_after = false;
};

// Home and the instrument page use the function-key captions to decide
// which actions the desktop binds, even before a menu opens.
inline constexpr Item open_workspace{Action::open_project, "File", "Open Project…", ImGuiKey_F2, "F2", Modifiers::none};
inline constexpr Item new_instrument{Action::new_instrument, "File", "New Instrument", ImGuiKey_F3, "F3", Modifiers::none, true};
inline constexpr Item attach_run{Action::attach_session, "File", "Attach Session…", ImGuiKey_F4, "F4", Modifiers::none};
inline constexpr Item live_page{Action::live_page, "View", "Live Page", ImGuiKey_F5, "F5", Modifiers::none, false, true};

// The application menu inserts Settings before Services. The remaining
// menus precede Window. Only the Builder supplies settings, creation and save.
inline constexpr Item items[] = {
    {Action::settings,       "",     "Settings…",       ImGuiKey_Comma, ",",  Modifiers::primary, true, true},
    open_workspace,
    new_instrument,
    attach_run,
    {Action::save,           "File", "Save",            ImGuiKey_S,     "S",  Modifiers::primary, true},
    {Action::close,          "File", "Close Window",    ImGuiKey_W,     "W",  Modifiers::primary},
    {Action::undo,           "Edit", "Undo",            ImGuiKey_Z,     "Z",  Modifiers::primary},
    {Action::redo,           "Edit", "Redo",            ImGuiKey_Z,     "Z",  Modifiers::primary_shift},
    {Action::find,           "Edit", "Find",            ImGuiKey_F,     "F",  Modifiers::primary},
    {Action::command,        "View", "Command",         ImGuiKey_K,     "K",  Modifiers::primary},
    live_page,
    {Action::zoom_in,        "View", "Zoom In",         ImGuiKey_Equal, "=",  Modifiers::primary},
    {Action::zoom_out,       "View", "Zoom Out",        ImGuiKey_Minus, "-",  Modifiers::primary},
    {Action::zoom_reset,     "View", "Actual Size",     ImGuiKey_0,     "0",  Modifiers::primary},
};

constexpr const Item* find(Action action) {
    for (const auto& item : items)
        if (item.action == action) return &item;
    return nullptr;
}

template<class Add>
void for_each_item(bool builder, Add add) {
    for (const auto& item : items)
        if (builder || !item.builder_only) add(item);
}

// The shortcut API exposes constant C strings, also during static initialization.
template<Action action, std::size_t N>
constexpr auto primary_caption(const char (&prefix)[N]) {
    constexpr auto& item = *find(action);
    static_assert(item.modifiers == Modifiers::primary);
    constexpr std::string_view label = item.label;
    std::array<char, N + label.size()> text{};
    for (std::size_t i = 0; i < N - 1; ++i) text[i] = prefix[i];
    for (std::size_t i = 0; i < label.size(); ++i) text[N - 1 + i] = label[i];
    return text;
}

}  // namespace caliper_host::desktop_menu
