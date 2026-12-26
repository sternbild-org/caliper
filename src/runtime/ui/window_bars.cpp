#include "runtime/ui/window_bars.h"

#include "runtime/ui/bar_item_draw.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

namespace caliper_ui {

using caliper_builder::PageTab;
using caliper_builder::StatusTone;

namespace {

constexpr const char* kOriginalNote = "Original. Make a copy to rename or remove it.";

ImRect last_item() { return {ImGui::GetItemRectMin(), ImGui::GetItemRectMax()}; }

// The sizes of the marks at text scale 1, in pixels.
struct MarkSizes {
    float gap, dot, diamond;   // the space before a mark, and the half sizes

    MarkSizes() {
        const float scale = sternbild::ui_scale();
        gap = std::round(5.0f * scale);
        dot = std::max(2.0f, 2.5f * scale);
        diamond = std::max(3.0f, std::round(3.5f * scale));
    }
};

void loss_tooltip(const std::string& loss) {
    if (loss.empty() || !ImGui::BeginItemTooltip()) return;
    ImGui::PushFont(sternbild::fonts().ui, sternbild::font_size::ui_small);
    ImGui::PushStyleColor(ImGuiCol_Text, sternbild::col::warning);
    ImGui::TextUnformatted(loss.data(), loss.data() + loss.size());
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::EndTooltip();
}

// The menu of a tab. Each item opens a dialog or asks first, thus each ends with an ellipsis, and Remove stands apart
// (macOS menus: Finder, Xcode).
void draw_tab_menu(const PageTab& tab, bool read_only, TabRowRequest& request, BarItems& items) {
    const auto item = [&](const char* text, const char* name, TabAction action) {
        const std::string control = std::string("tab-menu:") + name;
        if (ControlPress::item(control, text, [](auto id) { return ImGui::MenuItem(id); })) {
            request.action = action;
            request.action_id = tab.id;
        }
        items[control] = last_item();
    };
    item("Open as Copy\xe2\x80\xa6", "open-copy", TabAction::open_copy);
    item("Duplicate\xe2\x80\xa6", "duplicate", TabAction::duplicate);
    if (!read_only) {
        item("Rename\xe2\x80\xa6", "rename", TabAction::rename);
        ImGui::Separator();
        item("Remove\xe2\x80\xa6", "remove", TabAction::remove);
    }
    sternbild::menu_end();
}

}  // namespace

float tab_marks_width(const TabMarks& marks) {
    const MarkSizes size;
    return (marks.unread ? size.gap + std::ceil(2.0f * size.dot) : 0.0f) +
           (marks.loss ? size.gap + std::ceil(2.0f * size.diamond) : 0.0f);
}

void draw_tab_marks(ImDrawList* dl, const ImRect& tab, float label_end_x, const TabMarks& marks) {
    if (!marks.any() || tab.GetWidth() <= 0.0f || tab.GetHeight() <= 0.0f) return;
    const MarkSizes size;
    const float cy = std::floor((tab.Min.y + tab.Max.y) * 0.5f) + 0.5f;
    float x = std::floor(label_end_x) + size.gap;
    dl->PushClipRect(tab.Min, tab.Max, true);
    if (marks.unread) {
        const float cx = std::floor(x + size.dot) + 0.5f;
        dl->AddCircleFilled(ImVec2(cx, cy), size.dot, ImGui::GetColorU32(sternbild::col::live_mark), 12);
        x = cx + size.dot + size.gap;
    }
    if (marks.loss) {
        const float cx = std::floor(x + size.diamond) + 0.5f;
        sternbild::diamond(dl, ImVec2(cx, cy), size.diamond, ImGui::GetColorU32(sternbild::col::warning), true);
    }
    dl->PopClipRect();
}

std::string TabRow::marks(const std::string& id) const {
    const auto it = marks_.find(id);
    return it == marks_.end() ? std::string() : it->second;
}

TabRowRequest TabRow::draw(const TabRowInput& in, BarItems& items) {
    marks_.clear();
    hovered_item_.clear();
    layout_pending_ = false;
    // A project with one instrument shows its tab too, as JetBrains, VS Code
    // and Xcode show a single editor tab, thus the plus is always at hand.
    if (in.tabs.empty()) {
        last_ids_.clear();
        return {};
    }
    TabRowRequest request;
    std::string target, visible;
    // ImGui selects a tab on a right click, to mark the target of its menu. The
    // menu does not open the instrument (the tab menu of VS Code acts on its tab
    // and leaves the editor that shows), thus the row goes back to the
    // current tab after it.
    bool menu_click = false;
    const bool order_changed = !std::equal(in.tabs.begin(), in.tabs.end(), last_ids_.begin(), last_ids_.end(),
                                           [](const PageTab& tab, const std::string& id) { return tab.id == id; });
    if (order_changed || in.current != last_current_) sync_selection_ = true;
    last_current_ = in.current;
    sternbild::control_bar_begin();
    if (ImGui::IsWindowAppearing()) sync_selection_ = true;
    // The overline marks the visible tab. The row scrolls when tabs overflow.
    if (ImGui::BeginTabBar("Project instruments", ImGuiTabBarFlags_FittingPolicyScroll |
                                                      ImGuiTabBarFlags_DrawSelectedOverline)) {
        // Keep the current tab and its title legible while a load disables the row.
        constexpr float kDisabledTabAlpha = 0.75f;
        ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, kDisabledTabAlpha);
        if (order_changed) {
            // ImGui retains the old layout when a title change moves an existing tab.
            auto* bar = ImGui::GetCurrentContext()->CurrentTabBar;
            while (!bar->Tabs.empty()) ImGui::TabBarRemoveTab(bar, bar->Tabs.back().ID);
            last_ids_.clear();
            for (const auto& tab : in.tabs) last_ids_.push_back(tab.id);
        }
        for (const auto& tab : in.tabs) {
            const bool selected = tab.id == in.current;
            const bool enabled = tab.opens() && !in.busy;
            std::string marks = tab.original ? "Original" : "";
            if (tab.unsaved) marks += marks.empty() ? "unsaved" : " \xc2\xb7 unsaved";
            marks_[tab.id] = marks;
            // The data of the current tab is on the page, also in the browser while the app window shows Home.
            const TabMarks shown{tab.unread && !selected, !tab.loss.empty()};
            // The marks draw over spaces after the name. ImGui measures the name with them.
            const std::string label = tab.name + (shown.unread && shown.loss ? "     " : shown.any() ? "   " : "") +
                                      "###project-tab-" + tab.id;
            if (selected) ImGui::PushStyleColor(ImGuiCol_TabHovered, sternbild::col::selection_surface);
            ImGui::BeginDisabled(!enabled);
            ImGuiTabItemFlags flags = selected && sync_selection_ ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            if (tab.unsaved) flags |= ImGuiTabItemFlags_UnsavedDocument;
            if (ImGui::BeginTabItem(label.c_str(), nullptr, flags)) {
                visible = tab.id;
                ImGui::EndTabItem();
            }
            const bool clicked = pressed("tab:" + tab.id, ImGui::IsItemClicked());
            if (enabled && ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride)) hovered_item_ = "tab:" + tab.id;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup) &&
                (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseReleased(ImGuiMouseButton_Right)))
                menu_click = true;
            ImGui::EndDisabled();
            if (selected) ImGui::PopStyleColor();
            const ImRect rect = last_item();
            if (rect.GetWidth() > 0 && ImGui::IsItemVisible()) {
                draw_tab_marks(ImGui::GetWindowDrawList(), rect,
                               rect.Min.x + ImGui::GetStyle().FramePadding.x + ImGui::CalcTextSize(tab.name.c_str()).x, shown);
                items["tab:" + tab.id] = rect;
                if (selected) items["selected-tab:" + tab.id] = rect;
            }
            sternbild::item_help(nullptr, !tab.opens() ? tab.refusal.c_str() : tab.original ? kOriginalNote : nullptr);
            if (tab.opens()) loss_tooltip(tab.loss);
            if (in.file_actions) {
                ImGui::PushID(tab.id.c_str());
                if (pressed("tab-actions:" + tab.id, false, enabled)) ImGui::OpenPopup("##tab_menu");
                if (enabled && ImGui::BeginPopupContextItem("##tab_menu")) {
                    draw_tab_menu(tab, in.read_only && in.read_only->count(tab.id), request, items);
                    ImGui::EndPopup();
                }
                ImGui::PopID();
            }
            const bool picked_from_list = !sync_selection_ && visible == tab.id && !in.current.empty();
            if (enabled && !selected && (clicked || picked_from_list)) target = tab.id;
        }
        // New Instrument at the end of the row (VS Code, JetBrains, Chrome).
        if (in.new_instrument) {
            ImGui::BeginDisabled(in.busy);
            if (pressed("tab:new", ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip)))
                request.new_instrument = true;
            if (!in.busy && ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride)) hovered_item_ = "tab:new";
            ImGui::EndDisabled();
            sternbild::item_help(in.busy || !*in.new_instrument_key ? nullptr : in.new_instrument_key, "New Instrument");
            items["tab:new"] = last_item();
        }
        ImGui::PopStyleVar();
        // ImGui lays out new tabs and applies queued selection at the next
        // TabBarLayout. A scrolling row can still move their rectangles.
        const auto& bar = *ImGui::GetCurrentContext()->CurrentTabBar;
        layout_pending_ = bar.TabsAddedNew || bar.NextSelectedTabId || bar.ScrollingAnim != bar.ScrollingTarget;
        ImGui::EndTabBar();
    }
    // Restore the displayed tab while the command or the save question is pending.
    sync_selection_ = menu_click || !target.empty() || in.busy || (!in.current.empty() && visible != in.current);
    sternbild::control_bar_end();
    request.open = target;
    return request;
}

bool draw_bar_action(const BarAction& a, ImRect& place) {
    const char* note = a.note.empty() ? nullptr : a.note.c_str();
    bool native = false;
    if (a.primary) {
        ImGui::BeginDisabled(!a.enabled);
        native = sternbild::solid_button(a.label.c_str());
        ImGui::EndDisabled();
        sternbild::item_help(nullptr, note);
    } else {
        native = sternbild::key_button(a.key.c_str(), a.label.c_str(), a.enabled, note);
    }
    const bool second_click = a.takes_turns && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
                              ImGui::GetIO().MouseClickedLastCount[ImGuiMouseButton_Left] > 1;
    const bool now = pressed(a.name, native && !second_click, a.enabled);
    place = last_item();
    if (a.on) ImGui::GetWindowDrawList()->AddRect(place.Min, place.Max, sternbild::col::bronze, 0.0f, 0, 1.0f);
    return now;
}

float bar_action_width(const BarAction& a) {
    return a.primary ? sternbild::solid_button_size(a.label.c_str()).x : sternbild::key_button_width(a.label.c_str());
}

BarAction lock_layout_action(bool locked, bool enabled) {
    BarAction action{"bar:lock", "Lock Layout"};
    if (enabled) action.note = locked ? "Layout is locked. Click to unlock." : "Lock layout and prevent closing components";
    action.enabled = enabled;
    action.on = locked;
    return action;
}

BarAction run_action(bool again) {
    BarAction action{"page:run", again ? "Run Again" : "Run"};
    action.primary = action.takes_turns = true;
    return action;
}

std::optional<BarAction> stop_action(const caliper_builder::PageStop& stop) {
    if (stop.run.empty()) return std::nullopt;
    BarAction action{"page:stop", stop.stopping ? "Stopping" : "Stop"};
    action.note = stop.stopping ? "Caliper App asked the run " + stop.run + " to end." : "End the run " + stop.run + ".";
    action.enabled = !stop.stopping;
    action.takes_turns = true;
    return action;
}

PageBarRequest draw_page_bar(const PageBarInput& in, BarItems& items) {
    PageBarRequest out;
    if (!in.stays && in.leading.empty() && in.title.empty() && !in.command_input && !in.group && in.actions.empty()) return out;
    if (!sternbild::page_bar_begin()) return out;
    bool empty = true;   // a separator stands only between two parts of the bar
    const auto next_part = [&] {
        if (!std::exchange(empty, false)) ImGui::Separator();
    };
    const auto button = [&](const BarAction& a, bool in_popup) {
        const bool now = draw_bar_action(a, items[a.name]);
        if (in.drawn) in.drawn(a.name);
        if (!now) return;
        if (in_popup) ImGui::CloseCurrentPopup();
        out.action = a.name;
    };
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    if (!in.leading.empty()) next_part();
    for (const auto& action : in.leading) button(action, false);

    float actions_width = in.actions.empty() ? 0.0f : -gap;
    for (const auto& action : in.actions) actions_width += bar_action_width(action) + gap;
    const float overflow_width = sternbild::key_button_width("Actions");
    const float group_width = in.group ? in.group->width + 2.0f * gap : 0.0f;
    const float command_width = in.command_input ? in.command_input->width + gap : 0.0f;
    const float end = ImGui::GetWindowContentRegionMax().x - sternbild::metric::pad;
    const float room = end - ImGui::GetCursorPosX();
    // The actions go into one menu when the bar has no room for them, and then the group too.
    const bool compact = !in.actions.empty() && room < actions_width + group_width + command_width;
    const bool merge_group = in.group && compact && room < overflow_width + group_width + command_width;
    const float right = end - (compact ? overflow_width : actions_width);
    const float group_space = merge_group ? 0.0f : group_width;
    const bool title_fits = (in.actions.empty() && !in.group) ||
        ImGui::GetCursorPosX() + ImGui::CalcTextSize(in.title.c_str()).x + 3.0f * gap < right - group_space;
    if (!in.title.empty() && !in.command_input && title_fits) {
        next_part();
        ImGui::PushStyleColor(ImGuiCol_Text, sternbild::col::secondary);
        ImGui::TextUnformatted(in.title.c_str());
        items["page:title"] = last_item();
        ImGui::PopStyleColor();
    }
    if (in.command_input) {
        next_part();
        in.command_input->draw(right - group_space - ImGui::GetCursorPosX() - gap, false);
    }
    if (in.group && !merge_group) {
        next_part();
        in.group->draw(right - ImGui::GetCursorPosX() - gap, false);
    }
    if (!in.actions.empty() && right > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(right);
    if (!compact) {
        for (const auto& action : in.actions) button(action, false);
    } else {
        if (pressed("page:actions", sternbild::key_button("", "Actions"))) ImGui::OpenPopup("Page actions");
        items["page:actions"] = last_item();
        if (in.drawn) in.drawn("page:actions");
        if (ImGui::BeginPopup("Page actions")) {
            if (merge_group) {
                in.group->draw(0.0f, true);
                ImGui::Separator();
            }
            for (const auto& action : in.actions) button(action, true);
            ImGui::EndPopup();
        }
        out.group_hidden = merge_group && !ImGui::IsPopupOpen("Page actions");
    }
    ImGui::EndMainMenuBar();
    return out;
}

namespace {

struct PlateColors {
    ImU32 fill, border, mark, text;
    bool filled;
};

PlateColors plate_colors(StatusTone tone) {
    namespace col = sternbild::col;
    switch (tone) {
        case StatusTone::off: return {col::ground, col::rule_faint, col::faint, col::secondary, false};
        case StatusTone::idle: return {col::ground, col::rule_faint, col::secondary, col::secondary, false};
        case StatusTone::starting: return {col::plate, col::caliper_teal_rule, col::live_mark, col::parchment, false};
        case StatusTone::ready: return {col::plate, col::rule, col::live_mark, col::parchment, true};
        case StatusTone::working: return {col::plate, col::caliper_teal_rule, col::live_mark, col::parchment, true};
        case StatusTone::active: return {col::plate, col::live_mark, col::live_mark, col::parchment, true};
        case StatusTone::asking: return {col::plate, col::primary_action, col::primary_action, col::parchment, true};
        case StatusTone::warning: return {col::plate, col::warning, col::warning, col::warning, true};
        case StatusTone::error: return {col::plate, col::status_error, col::status_error, col::error_text, true};
    }
    return {col::ground, col::rule_faint, col::secondary, col::secondary, false};
}

struct PlateSizes {
    caliper_alive::MeasuredText text;
    float pad_x, diamond_half, mark_slot, gap, width;

    explicit PlateSizes(std::string_view label) {
        const float scale = sternbild::ui_scale();
        text = caliper_alive::measure_text(sternbild::fonts().ui, sternbild::font_size::ui_small, label);
        pad_x = std::round(8.0f * scale);
        diamond_half = std::max(2.5f, std::round(3.5f * scale));
        mark_slot = std::round(diamond_half * 2.0f);
        gap = std::round(6.0f * scale);
        width = std::ceil(pad_x + mark_slot + gap + text.size.x + pad_x);
    }
};

}  // namespace

ImRect draw_status_plate(const caliper_builder::PageStatus& status) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (status.text.empty() || !window || window->SkipItems) return ImRect();

    const float scale = sternbild::ui_scale();
    const PlateSizes sizes(status.text);
    const auto& [mt, pad_x, diamond_half, mark_slot, gap, width] = sizes;
    const float height = std::floor(std::max(mt.size.y + std::round(5.0f * scale), std::round(18.0f * scale)));
    const float text_offset_y = std::floor((height - mt.size.y) * 0.5f);
    const float drop = std::max(0.0f, window->DC.CurrLineTextBaseOffset - text_offset_y);

    float y_pos = std::floor(window->DC.CursorPos.y + drop);
    const float win_bottom = window->Pos.y + window->Size.y;
    if (window->Size.y <= sternbild::metric::status_bar + 4.0f && y_pos + height > win_bottom - 1.0f)
        y_pos = std::floor(window->Pos.y + 1.0f + std::max(0.0f, (window->Size.y - 1.0f - height) * 0.5f));
    const ImVec2 pos(std::floor(window->DC.CursorPos.x), y_pos);
    const ImRect bb(pos, ImVec2(pos.x + width, pos.y + height));

    ImGui::ItemSize(ImVec2(width, height + drop), text_offset_y + drop);
    if (!ImGui::ItemAdd(bb, 0)) return bb;

    ImDrawList* dl = window->DrawList;
    const PlateColors colors = plate_colors(status.tone);
    dl->AddRectFilled(bb.Min, bb.Max, caliper_alive::styled_col(colors.fill));
    caliper_alive::draw_box_1px(dl, bb, caliper_alive::styled_col(colors.border));
    const ImVec2 centre(std::floor(bb.Min.x + pad_x + diamond_half) + 0.5f,
                        std::floor((bb.Min.y + bb.Max.y) * 0.5f) + 0.5f);
    sternbild::diamond(dl, centre, diamond_half, caliper_alive::styled_col(colors.mark), colors.filled);
    caliper_alive::draw_text_sv(dl, mt.font, mt.font_size, ImVec2(bb.Min.x + pad_x + mark_slot + gap, bb.Min.y + text_offset_y),
                                colors.text, status.text);
    if (!status.note.empty()) caliper_alive::draw_tooltip_text(status.note, sternbild::col::parchment, false);
    return bb;
}

StatusItem status_plate_item(StatusFact fact, caliper_builder::PageStatus status, std::string name) {
    StatusItem item{fact, status.text, {}, std::move(name)};
    item.width = PlateSizes(status.text).width;
    item.draw = [status = std::move(status)] { return draw_status_plate(status); };
    return item;
}

StatusItem renderer_item(std::string name) {
    for (char& c : name) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return {StatusFact::renderer, std::move(name)};
}

StatusItem allow_all_item(std::string agents) {
    return {StatusFact::permission, std::move(agents), {}, {}, sternbild::col::bronze};
}

void add_instrument_items(std::vector<StatusItem>& items, const InstrumentFacts& facts) {
    if (!facts.workspace.empty()) items.push_back({StatusFact::workspace, "workspace " + facts.workspace});
    if (!facts.shown) return;
    const auto count = [](std::size_t n, const char* one) { return std::to_string(n) + ' ' + one + (n == 1 ? "" : "s"); };
    items.push_back({StatusFact::panels, count(facts.shown->panels, "panel")});
    items.push_back({StatusFact::sources, count(facts.shown->sources, "source")});
    if (facts.shown->layout_locked) items.push_back({StatusFact::layout, "layout locked"});
    if (facts.shown->unsaved) items.push_back({StatusFact::unsaved, "unsaved"});
}

void draw_status_items(const std::vector<StatusItem>& items, BarItems& drawn) {
    ImGui::PushFont(sternbild::fonts().ui, sternbild::font_size::ui_small);
    const float separator = sternbild::status_separator_width();
    std::vector<float> widths;
    std::vector<std::size_t> order;   // of the items that go, the first one first
    float room = ImGui::GetContentRegionAvail().x + separator;
    for (std::size_t i = 0; i < items.size(); ++i) {
        widths.push_back(separator + (items[i].draw ? items[i].width : ImGui::CalcTextSize(items[i].text.c_str()).x));
        room -= widths.back();
        order.push_back(items.size() - 1 - i);
    }
    ImGui::PopFont();
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return items[a].fact < items[b].fact; });
    std::vector<bool> shown(items.size(), true);
    for (std::size_t i = 0; i < order.size() && room < 0.0f; ++i) {
        shown[order[i]] = false;
        room += widths[order[i]];
    }
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (!shown[i]) continue;
        const StatusItem& item = items[i];
        ImRect rect;
        if (item.draw) {
            sternbild::status_item_next();
            rect = item.draw();
        } else {
            sternbild::status_item(item.text.c_str(), item.color);
            rect = last_item();
            if (!item.note.empty() && ImGui::BeginItemTooltip()) {
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 35.0f);   // the width of a tooltip in the ImGui demo
                ImGui::TextUnformatted(item.note.c_str());
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
        }
        if (!item.name.empty()) drawn[item.name] = rect;
    }
}

}  // namespace caliper_ui
