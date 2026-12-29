#include "runtime/interface_engine/ui_layout_scope.h"

#include "runtime/interface_engine/ui_backend.h"

#include "lualib.h"

namespace caliper_ui {

namespace {

constexpr int kMaxLayoutDepth = 32;
constexpr int kMaxTableDepth = 4;
constexpr int kMaxTabBarDepth = 4;

}  // namespace

void UiLayoutScope::check_nesting(lua_State* state) const {
    if (nesting_ >= kMaxLayoutDepth)
        luaL_error(state, "UI layout nesting depth exceeds maximum (%d)", kMaxLayoutDepth);
}

void UiLayoutScope::check_table(lua_State* state) const {
    if (tables_ >= kMaxTableDepth)
        luaL_error(state, "table nesting depth exceeds maximum (%d)", kMaxTableDepth);
}

void UiLayoutScope::check_tab_bar(lua_State* state) const {
    if (tab_bars_ >= kMaxTabBarDepth)
        luaL_error(state, "tab bar nesting depth exceeds maximum (%d)", kMaxTabBarDepth);
}

bool UiLayoutScope::controls_match(const UiLayoutScope& entry) const {
    return tables_ == entry.tables_ && tab_bars_ == entry.tab_bars_ &&
           tab_items_ == entry.tab_items_ && disabled_ == entry.disabled_;
}

bool UiLayoutScope::leave(const UiLayoutScope& entry, bool surfaces_match) {
    --nesting_;
    // Only the frame checkpoint can unwind these scopes in order. A Luau pcall
    // can catch a script error, so keep the first mismatch until the frame ends.
    if (error_) return false;
    if (tables_ != entry.tables_)
        error_ = "Unbalanced table scope in layout callback.";
    else if (!controls_match(entry) || areas_ != entry.areas_ || !surfaces_match)
        error_ = "Unbalanced scope in layout callback.";
    return !error_;
}

void UiLayoutScope::end_table(UiBackend& backend) {
    if (table_open()) {
        --tables_;
        backend.end_table();
    }
}

void UiLayoutScope::end_tab_bar(UiBackend& backend) {
    while (tab_item_open())
        end_tab_item(backend);
    if (tab_bar_open()) {
        --tab_bars_;
        backend.end_tab_bar();
    }
}

void UiLayoutScope::end_tab_item(UiBackend& backend) {
    if (tab_item_open()) {
        --tab_items_;
        backend.end_tab_item();
    }
}

void UiLayoutScope::end_disabled(UiBackend& backend) {
    if (disabled_ > 0) {
        --disabled_;
        backend.disabled_end();
    }
}

void UiLayoutScope::end_area(UiBackend& backend) {
    if (areas_ > 0)
        --areas_;
    backend.area_end();
}

void UiLayoutScope::finish_disabled(UiBackend& backend) {
    while (disabled_ > 0) {
        backend.disabled_end();
        --disabled_;
    }
}

void UiLayoutScope::abort(UiBackend& backend) {
    finish_disabled(backend);
    reset();
}

void UiLayoutScope::finish(UiBackend& backend) {
    while (tab_item_open()) {
        backend.end_tab_item();
        --tab_items_;
    }
    while (tab_bar_open()) {
        backend.end_tab_bar();
        --tab_bars_;
    }
    while (table_open()) {
        backend.end_table();
        --tables_;
    }
    finish_disabled(backend);
}

}  // namespace caliper_ui
