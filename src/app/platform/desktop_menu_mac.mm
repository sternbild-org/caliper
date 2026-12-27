// AppKit owns the menus. The frame thread installs items on the active
// window and discards queued selections when that window loses focus.
#include "app/platform/desktop_menu_items.h"

#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#import <AppKit/AppKit.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <deque>
#include <utility>

namespace {

using Action = caliper_host::DesktopMenu::Action;
namespace menu = caliper_host::desktop_menu;
constexpr NSEventModifierFlags command_mask = NSEventModifierFlagCommand;
constexpr NSEventModifierFlags shift_mask = NSEventModifierFlagShift;
constexpr NSEventModifierFlags chord_mask = command_mask | shift_mask |
    NSEventModifierFlagOption | NSEventModifierFlagControl;

NSString* key_equivalent(const menu::Item& item) {
    // AppKit and ImGui both number function keys consecutively from F1.
    if (item.key >= ImGuiKey_F1 && item.key <= ImGuiKey_F24) {
        const unichar key = NSF1FunctionKey + (item.key - ImGuiKey_F1);
        return [NSString stringWithCharacters:&key length:1];
    }
    return [NSString stringWithUTF8String:item.label].lowercaseString;
}

NSEventModifierFlags native_modifiers(menu::Modifiers modifiers) {
    if (modifiers == menu::Modifiers::none) return 0;
    return modifiers == menu::Modifiers::primary_shift ? command_mask | shift_mask : command_mask;
}

struct Selection {
    Action action;
    ImGuiID active_item;
};

// Keep a click's chord separate from real input already in the frame. ImGui's
// input queue processes the press before the release and modifier restoration.
void queue_chord(const menu::Item& chord) {
    ImGuiIO& io = ImGui::GetIO();
    const ImGuiKey command = io.ConfigMacOSXBehaviors ? ImGuiMod_Ctrl : ImGuiMod_Super;
    ImGuiKeyChord mods = ImGuiMod_None;
    if (chord.modifiers != menu::Modifiers::none) mods |= command;
    if (chord.modifiers == menu::Modifiers::primary_shift) mods |= ImGuiMod_Shift;

    const ImGuiKeyChord before = io.KeyMods;
    const auto set_modifiers = [&](ImGuiKeyChord desired) {
        if ((before ^ mods) & ImGuiMod_Ctrl)
            io.AddKeyEvent(io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl, desired & ImGuiMod_Ctrl);
        if ((before ^ mods) & ImGuiMod_Super)
            io.AddKeyEvent(io.ConfigMacOSXBehaviors ? ImGuiMod_Ctrl : ImGuiMod_Super, desired & ImGuiMod_Super);
        if ((before ^ mods) & ImGuiMod_Shift)
            io.AddKeyEvent(ImGuiMod_Shift, desired & ImGuiMod_Shift);
        if ((before ^ mods) & ImGuiMod_Alt)
            io.AddKeyEvent(ImGuiMod_Alt, desired & ImGuiMod_Alt);
    };
    set_modifiers(mods);
    io.AddKeyEvent(chord.key, true);
    io.AddKeyEvent(chord.key, false);
    set_modifiers(before);
}

}  // namespace

@interface CaliperDesktopMenuTarget : NSObject <NSMenuItemValidation> {
@public
    __weak NSWindow* window;
    caliper_host::DesktopMenu::Enabled enabled;
    std::deque<Selection> pending;
}
- (BOOL)hasActiveWindow;
- (void)selectItem:(NSMenuItem*)item;
@end

@implementation CaliperDesktopMenuTarget
- (BOOL)hasActiveWindow {
    NSWindow* host = window;
    return host.isVisible && NSApp.isActive && NSApp.keyWindow == host && !NSApp.modalWindow &&
           !host.attachedSheet && host.firstResponder == host.contentView;
}

- (BOOL)validateMenuItem:(NSMenuItem*)item {
    return [self hasActiveWindow] && enabled(static_cast<Action>(item.tag));
}

- (void)selectItem:(NSMenuItem*)item {
    if (![self validateMenuItem:item]) return;
    const Action action = static_cast<Action>(item.tag);
    NSEvent* event = NSApp.currentEvent;
    if (event.type == NSEventTypeKeyDown && (!event.window || event.window == window) &&
        (event.modifierFlags & chord_mask) == item.keyEquivalentModifierMask &&
        [event.charactersIgnoringModifiers.lowercaseString isEqualToString:item.keyEquivalent.lowercaseString]) {
        // AppKit consumes this key equivalent. Give the original event to the
        // same responder that receives the other GLFW key presses and releases.
        [window.contentView keyDown:event];
        return;
    }
    if (event.type == NSEventTypeKeyDown && event.isARepeat) return;
    pending.push_back({action, ImGui::GetActiveID()});
}
@end

namespace caliper_host {

struct DesktopMenu::Impl {
    CaliperDesktopMenuTarget* target = [CaliperDesktopMenuTarget new];
    NSMutableArray<NSMenuItem*>* installed = [NSMutableArray new];

    NSMenuItem* item(const desktop_menu::Item& chord) {
        NSString* title = [NSString stringWithUTF8String:chord.title];
        NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title
                                                    action:@selector(selectItem:) keyEquivalent:key_equivalent(chord)];
        item.target = target;
        item.tag = static_cast<int>(chord.action);
        item.keyEquivalentModifierMask = native_modifiers(chord.modifiers);
        item.allowsAutomaticKeyEquivalentLocalization = NO;
        return item;
    }

    NSMenu* submenu(NSMenu* bar, NSString* title) {
        NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title action:nullptr keyEquivalent:@""];
        NSMenu* menu = [[NSMenu alloc] initWithTitle:title];
        item.submenu = menu;
        NSMenu* window_menu = NSApp.windowsMenu;
        const NSInteger window_index = window_menu ? [bar indexOfItemWithSubmenu:window_menu] : -1;
        [bar insertItem:item atIndex:window_index < 0 ? bar.numberOfItems : window_index];
        [installed addObject:item];
        return menu;
    }
};

DesktopMenu::DesktopMenu(GLFWwindow* window, Enabled enabled)
    : impl_(std::make_unique<Impl>()) {
    @autoreleasepool {
        NSMenu* bar = NSApp.mainMenu;
        if (!bar.numberOfItems) return;
        impl_->target->window = glfwGetCocoaWindow(window);
        impl_->target->enabled = std::move(enabled);

#if CALIPER_WITH_BUILDER
        constexpr bool builder = true;
#else
        constexpr bool builder = false;
#endif
        NSMenu* menu = [bar itemAtIndex:0].submenu;
        std::string_view current;
        desktop_menu::for_each_item(builder, [&](const desktop_menu::Item& row) {
            if (row.menu != current) {
                current = row.menu;
                menu = impl_->submenu(bar, [NSString stringWithUTF8String:current.data()]);
            }
            if (!menu) return;
            const auto add = [&](NSMenuItem* entry) {
                if (!row.menu.empty()) {
                    [menu addItem:entry];
                    return;
                }
                // The application menu belongs to GLFW. Remove only our additions at exit.
                NSMenu* services = NSApp.servicesMenu;
                const NSInteger index = services ? [menu indexOfItemWithSubmenu:services] : -1;
                [menu insertItem:entry atIndex:index < 0 ? menu.numberOfItems : index];
                [impl_->installed addObject:entry];
            };
            add(impl_->item(row));
            if (row.separator_after) add([NSMenuItem separatorItem]);
        });
    }
}

DesktopMenu::~DesktopMenu() {
    @autoreleasepool {
        for (NSMenuItem* item in impl_->installed) [item.menu removeItem:item];
    }
}

void DesktopMenu::dispatch() {
    auto& pending = impl_->target->pending;
    if (pending.empty()) return;
    const auto& events = ImGui::GetCurrentContext()->InputEventsQueue;
    if (![impl_->target hasActiveWindow] ||
        std::any_of(events.begin(), events.end(), [](const auto& event) {
            return event.Type == ImGuiInputEventType_Focus && !event.AppFocused.Focused;
        })) {
        pending.clear();
        return;
    }
    if (std::any_of(events.begin(), events.end(), [](const auto& event) {
            return event.Type != ImGuiInputEventType_MousePos;
        })) return;

    const auto selection = pending.front();
    pending.pop_front();
    const auto& chord = *desktop_menu::find(selection.action);
    if (selection.active_item == ImGui::GetActiveID() && impl_->target->enabled(selection.action) &&
        !ImGui::IsKeyDown(chord.key))
        queue_chord(chord);
}

}  // namespace caliper_host
