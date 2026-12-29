// The piece thread owns one layout scope per VM. It tracks nested callbacks and open controls.
// Luau reports depth errors. The backend closes the remaining controls when the frame ends.
#pragma once

#include "lua.h"

namespace caliper_ui {

class UiBackend;

class UiLayoutScope {
public:
    void check_nesting(lua_State* state) const;
    void check_table(lua_State* state) const;
    void check_tab_bar(lua_State* state) const;
    void enter() { ++nesting_; }
    bool leave(const UiLayoutScope& entry, bool surfaces_match);
    const char* error() const { return error_; }
    bool controls_match(const UiLayoutScope& entry) const;

    bool table_open() const { return tables_ > 0; }
    bool tab_bar_open() const { return tab_bars_ > 0; }
    bool tab_item_open() const { return tab_items_ > 0; }
    int area_depth() const { return areas_; }

    void begin_table() { ++tables_; }
    void begin_tab_bar() { ++tab_bars_; }
    void begin_tab_item() { ++tab_items_; }
    void begin_disabled() { ++disabled_; }
    void begin_area() { ++areas_; }
    void end_table(UiBackend& backend);
    void end_tab_bar(UiBackend& backend);
    void end_tab_item(UiBackend& backend);
    void end_disabled(UiBackend& backend);
    void end_area(UiBackend& backend);

    void reset() { *this = {}; }
    void abort(UiBackend& backend);
    void finish(UiBackend& backend);

private:
    void finish_disabled(UiBackend& backend);

    int tables_ = 0;
    int tab_bars_ = 0;
    int tab_items_ = 0;
    int disabled_ = 0;
    int areas_ = 0;
    int nesting_ = 0;
    const char* error_ = nullptr;
};

}  // namespace caliper_ui
