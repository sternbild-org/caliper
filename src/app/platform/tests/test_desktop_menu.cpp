// Compare the desktop actions with the AppKit menu contract. Each case
// reads static data on one thread and needs no window or input events.
#include "app/platform/desktop_menu_items.h"

#include <doctest/doctest.h>

#include <string_view>
#include <vector>

namespace {
using namespace caliper_host::desktop_menu;

TEST_CASE("desktop menu keeps each action on its original key and in menu order") {
    for (const bool builder : {false, true}) {
        CAPTURE(builder);
        std::vector<const Item*> visible;
        for_each_item(builder, [&](const Item& item) { visible.push_back(&item); });
        std::size_t index = 0;
        auto check = [&](Action action, std::string_view menu, std::string_view title,
                         ImGuiKey key, std::string_view label, Modifiers modifiers, bool separator = false) {
            CAPTURE(title);
            REQUIRE(index < visible.size());
            const auto* item = visible[index++];
            CHECK(item == find(action));
            CHECK(item->menu == menu);
            CHECK(item->title == title);
            CHECK(item->key == key);
            CHECK(item->label == label);
            CHECK(item->modifiers == modifiers);
            CHECK(item->separator_after == separator);
        };

        if (builder) check(Action::settings, "", "Settings…", ImGuiKey_Comma, ",", Modifiers::primary, true);
        check(open_workspace.action, "File", open_workspace.title, ImGuiKey_F2, "F2", Modifiers::none);
        if (builder) check(new_instrument.action, "File", new_instrument.title, ImGuiKey_F3, "F3", Modifiers::none);
        check(attach_run.action, "File", attach_run.title, ImGuiKey_F4, "F4", Modifiers::none);
        if (builder) check(Action::save, "File", "Save", ImGuiKey_S, "S", Modifiers::primary);
        check(Action::close, "File", "Close Window", ImGuiKey_W, "W", Modifiers::primary);
        check(Action::undo, "Edit", "Undo", ImGuiKey_Z, "Z", Modifiers::primary);
        check(Action::redo, "Edit", "Redo", ImGuiKey_Z, "Z", Modifiers::primary_shift);
        check(Action::find, "Edit", "Find", ImGuiKey_F, "F", Modifiers::primary);
        check(Action::command, "View", "Command", ImGuiKey_K, "K", Modifiers::primary);
        check(live_page.action, "View", live_page.title, ImGuiKey_F5, "F5", Modifiers::none, true);
        check(Action::zoom_in, "View", "Zoom In", ImGuiKey_Equal, "=", Modifiers::primary);
        check(Action::zoom_out, "View", "Zoom Out", ImGuiKey_Minus, "-", Modifiers::primary);
        check(Action::zoom_reset, "View", "Actual Size", ImGuiKey_0, "0", Modifiers::primary);
        CHECK(index == visible.size());
    }
}
}  // namespace
