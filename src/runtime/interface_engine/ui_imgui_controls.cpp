// Tabs and segments share the item positions, hit tests and text alignment.
#include "runtime/interface_engine/ui_imgui_controls.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_imgui_flow.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_theme_values.h"
#include "runtime/loading/view_loading.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui::controls {
namespace {

// The panel publishes the Lua label and its space-free alias.
std::string widget_name(const std::string& panel, const std::string& label) {
    const auto requested = ControlPress::panel_press(panel);
    if (requested.empty()) return {};
    const auto name = "ui:" + panel + ":" + label;
    if (requested == name) return name;
    auto slug = label.substr(0, label.find("##"));
    for (auto& ch : slug)
        if (ch == ' ' || ch == '\t') ch = '_';
    return "ui:" + panel + ":" + slug;
}

ImU32 selection_mark(ImU32 accent) {
    return has_custom_accent(accent) ? accent : sternbild::accent().mark;
}

std::string truncate_utf8(std::string_view s, std::size_t max_bytes) {
    if (s.size() <= max_bytes)
        return std::string(s);
    std::size_t end = max_bytes;
    if (end > 0 && (static_cast<unsigned char>(s[end]) & 0xC0u) == 0x80u) {
        while (end > 0 && (static_cast<unsigned char>(s[end - 1]) & 0xC0u) == 0x80u)
            --end;
        if (end > 0)
            --end;
    }
    return std::string(s.substr(0, end));
}

enum class StripKind { Tabs, Segmented };

struct LookText {
    ImFont* font;
    float size;

    explicit LookText(const UiLookColors& look)
        : font(look.ui_font ? look.ui_font : ImGui::GetFont()),
          size(look.ui_size > 0.0f ? look.ui_size : ImGui::GetFontSize()) {}

    // The part of a label after `##` does not show.
    ImVec2 measure(const std::string& label) const {
        const char* raw = label.c_str();
        return font->CalcTextSizeA(size, FLT_MAX, 0.0f, raw, ImGui::FindRenderedTextEnd(raw));
    }
};

float strip_item_width(StripKind kind, ImVec2 text) {
    return std::ceil(text.x + 2.0f * (kind == StripKind::Tabs ? 12.0f : 10.0f));
}

float strip_width(StripKind kind, const UiLookColors& look, const std::vector<std::string>& items) {
    const LookText text(look);
    float width = 0.0f;
    for (const auto& item : items)
        width += strip_item_width(kind, text.measure(item));
    return width;
}

StripResult item_strip(StripKind kind, const UiLookColors& look, const std::string& label,
                       const std::vector<std::string>& items, std::optional<int> current, bool in_row) {
    if (items.empty())
        return {1, false, std::nullopt};

    const bool tabs = kind == StripKind::Tabs;
    const int n = static_cast<int>(items.size());
    ImGui::PushID(label.empty() ? (tabs ? "##tabs" : "##segmented") : label.c_str());
    const ImGuiID storage_key = tabs ? ImGui::GetID("##tabs_selected") : 0;
    // Only tabs without an explicit selection use the caller's ImGui storage.
    const int initial = current ? *current : ImGui::GetStateStorage()->GetInt(storage_key, 1);
    int active = std::clamp(initial, 1, n);
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (tabs && (!window || window->SkipItems)) {
        ImGui::PopID();
        return {active, false, std::nullopt};
    }

    ImDrawList* dl = window->DrawList;
    const LookText text(look);
    const float frame_h = ImGui::GetFrameHeight();
    const float h = tabs ? std::max(frame_h, text.size + 8.0f) : frame_h;
    const UiThemeTokens colors = theme_tokens(look);
    const ImU32 mark = selection_mark(look.accent);
    const float avail_x = tabs ? ImGui::GetContentRegionAvail().x : 0.0f;
    ImRect bounds;
    ImVec2 last_max;
    bool changed = false;

    // The rule below the tabs continues to the end of each line.
    const auto rule_to_edge = [&] {
        const float right = std::floor(bounds.Min.x + avail_x);
        if (tabs && !in_row && right > last_max.x)
            sternbild::rule_h(dl, last_max.x, right, last_max.y - 1.0f, colors.rule);
    };

    ImGuiFlow line;
    line.begin_group(false);
    // The lines of a strip touch, as its items do.
    ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, 0.0f);
    for (int i = 0; i < n; ++i) {
        const auto& item = items[static_cast<std::size_t>(i)];
        const char* raw = item.c_str();
        const char* text_end = ImGui::FindRenderedTextEnd(raw);
        const ImVec2 text_sz = text.measure(item);
        const float w = strip_item_width(kind, text_sz);
        if (i > 0)
            line.same_line(0.0f, 0.0f);
        line.before_item(w);

        ImGui::PushID(i);
        const ImVec2 p_min = ImFloor(ImGui::GetCursorScreenPos());
        const bool clicked = ImGui::InvisibleButton(tabs ? "##tab_btn" : "##seg_btn", ImVec2(w, h));
        const bool hovered = ImGui::IsItemHovered();
        const ImVec2 p_max(p_min.x + w, p_min.y + h);
        if (i == 0)
            bounds = ImRect(p_min, p_max);
        else if (p_min.y >= last_max.y)
            rule_to_edge();
        bounds.Add(ImRect(p_min, p_max));
        last_max = p_max;
        if (clicked && active != i + 1) {
            active = i + 1;
            changed = true;
            if (!current)
                ImGui::GetStateStorage()->SetInt(storage_key, active);
        }

        const bool selected = active == i + 1;
        if (dl) {
            ImU32 ink = colors.text;
            if (!tabs) {
                const ImU32 fill = selected ? mark : (hovered ? colors.plate_hover : colors.plate);
                // GetColorU32 applies the alpha of a disabled block, as for each other control.
                dl->AddRectFilled(p_min, p_max, ImGui::GetColorU32(fill));
                dl->AddRect(p_min, p_max, ImGui::GetColorU32(colors.rule_faint), 0.0f, 1.0f);
                ink = ImGui::GetColorU32(selected ? colors.ground : colors.text);
            } else if (selected) {
                dl->AddRectFilled(p_min, p_max, colors.plate);
                dl->AddRectFilled(p_min, ImVec2(p_max.x, p_min.y + 2.0f), mark);
                sternbild::rule_v(dl, p_min.x, p_min.y, p_max.y, colors.rule);
                sternbild::rule_v(dl, p_max.x - 1.0f, p_min.y, p_max.y, colors.rule);
            } else {
                if (hovered)
                    dl->AddRectFilled(p_min, p_max, colors.plate_hover);
                else
                    ink = colors.secondary;
                sternbild::rule_h(dl, p_min.x, p_max.x, p_max.y - 1.0f, colors.rule);
            }
            const ImVec2 text_pos(
                p_min.x + std::floor((w - text_sz.x) * 0.5f),
                p_min.y + std::floor((h - text_sz.y) * 0.5f));
            dl->AddText(text.font, text.size, text_pos, ink, raw, text_end);
        }
        ImGui::PopID();
    }
    rule_to_edge();
    const char* raw_label = label.c_str();
    const char* label_end = ImGui::FindRenderedTextEnd(raw_label);
    if (!tabs && label_end > raw_label) {
        line.same_line(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        line.before_item(text.measure(label).x);
        ImGui::AlignTextToFramePadding();
        if (look.ui_font)
            ImGui::PushFont(look.ui_font, text.size);
        ImGui::PushStyleColor(ImGuiCol_Text, colors.text);
        ImGui::TextUnformatted(raw_label, label_end);
        ImGui::PopStyleColor();
        if (look.ui_font)
            ImGui::PopFont();
    }
    ImGui::PopStyleVar();
    line.end_group();
    ImGui::PopID();
    return {active, changed, bounds};
}

// Dear ImGui puts the label of a control behind it.
float behind_width(const std::string& label) {
    const float width = label_width(label);
    return width > 0.0f ? ImGui::GetStyle().ItemInnerSpacing.x + width : 0.0f;
}

constexpr float kToggleTrackWidth = 34.0f;

}  // namespace

bool has_custom_accent(ImU32 accent) {
    return accent != 0 && accent != sternbild::col::bronze;
}

float label_width(const std::string& label) {
    const char* raw = label.c_str();
    return ImGui::CalcTextSize(raw, raw + label.size(), true).x;
}

float button_width(const std::string& label, float width) {
    return width > 0.0f ? width : label_width(label) + 2.0f * ImGui::GetStyle().FramePadding.x;
}

float checkbox_width(const std::string& label) {
    return ImGui::GetFrameHeight() + behind_width(label);
}

float toggle_width(const std::string& label, const UiLookColors& look) {
    const float width = LookText(look).measure(label).x;
    return kToggleTrackWidth + (width > 0.0f ? ImGui::GetStyle().ItemInnerSpacing.x + width : 0.0f);
}

float tabs_width(const UiLookColors& look, const std::vector<std::string>& items) {
    return strip_width(StripKind::Tabs, look, items);
}

float segmented_width(const UiLookColors& look, const std::vector<std::string>& items) {
    return strip_width(StripKind::Segmented, look, items);
}

float field_width(const std::string& label) {
    const auto& next = ImGui::GetCurrentContext()->NextItemData;
    const float width = (next.HasFlags & ImGuiNextItemDataFlags_HasWidth) != 0
        ? next.Width : ImGui::GetCurrentWindow()->DC.ItemWidth;
    return std::max(1.0f, std::floor(width)) + behind_width(label);
}

float labeled_row_width() {
    const auto& next = ImGui::GetCurrentContext()->NextItemData;
    return (next.HasFlags & ImGuiNextItemDataFlags_HasWidth) != 0 ? std::max(1.0f, next.Width) : 1.0f;
}

StripResult tabs(const UiLookColors& look, const std::string& id, const std::vector<std::string>& items,
                 std::optional<int> current, bool in_row) {
    return item_strip(StripKind::Tabs, look, id, items, current, in_row);
}

StripResult segmented(const UiLookColors& look, const std::string& label,
                      const std::vector<std::string>& items, int current) {
    return item_strip(StripKind::Segmented, look, label, items, current, false);
}

bool button(const std::string& panel, const std::string& label, float width, float height) {
    return pressed(widget_name(panel, label), ImGui::Button(label.c_str(), ImVec2(width, height)));
}

bool small_button(const std::string& panel, const std::string& label) {
    return pressed(widget_name(panel, label), ImGui::SmallButton(label.c_str()));
}

std::pair<bool, bool> checkbox(const std::string& panel, const std::string& label, bool value) {
    bool current = value;
    const bool changed = ControlPress::item(widget_name(panel, label), label.c_str(),
                                             [&](auto id) { return ImGui::Checkbox(id, &current); });
    return {current, changed};
}

std::pair<bool, bool> toggle(const std::string& panel, const std::string& label, bool value,
                             const UiLookColors& look) {
    const char* raw = label.c_str();
    const char* text_end = ImGui::FindRenderedTextEnd(raw);
    const bool has_visible_label = (text_end > raw);

    const LookText text(look);
    const float h = ImGui::GetFrameHeight();
    const float total_w = toggle_width(label, look);

    const ImVec2 pos = ImFloor(ImGui::GetCursorScreenPos());
    const char* id_cstr = label.empty() ? "##toggle" : raw;
    const bool clicked = pressed(widget_name(panel, label), ImGui::InvisibleButton(id_cstr, ImVec2(total_w, h)));
    const bool hovered = ImGui::IsItemHovered();
    const bool next = clicked ? !value : value;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (dl) {
        const UiThemeTokens colors = theme_tokens(look);
        const ImVec2 track_min = pos;
        const ImVec2 track_max(pos.x + kToggleTrackWidth, pos.y + h);
        const ImU32 track_fill = next ? selection_mark(look.accent) : (hovered ? colors.plate_hover : colors.plate);
        dl->AddRectFilled(track_min, track_max, track_fill);
        dl->AddRect(track_min, track_max, colors.rule, 0.0f, 1.0f);

        const float inset = std::min(3.0f, std::max(1.0f, std::floor(h * 0.15f)));
        const float thumb_sz = std::max(4.0f, h - 2.0f * inset);
        const float thumb_x = next ? (track_max.x - inset - thumb_sz) : (track_min.x + inset);
        const float thumb_y = track_min.y + inset;
        const ImU32 thumb_col = next ? colors.ground : colors.text;
        dl->AddRectFilled(
            ImVec2(thumb_x, thumb_y),
            ImVec2(thumb_x + thumb_sz, thumb_y + thumb_sz),
            thumb_col);

        if (has_visible_label) {
            const float text_x = track_max.x + ImGui::GetStyle().ItemInnerSpacing.x;
            const float text_y = pos.y + std::floor((h - text.measure(label).y) * 0.5f);
            dl->AddText(text.font, text.size, ImVec2(text_x, text_y), colors.text, raw, text_end);
        }
    }

    return {next, clicked};
}

std::pair<std::string, bool> input_text(const std::string& panel, const std::string& label,
                                        std::string_view value, const UiInputTextOptions& opts) {
    const std::size_t max_len = std::max<std::size_t>(
        1,
        std::min<std::size_t>(opts.max_length, limits::kInputTextBytesMax));

    const std::string initial = truncate_utf8(value, max_len);
    std::vector<char> buf(max_len + 1, '\0');
    if (!initial.empty())
        std::memcpy(buf.data(), initial.data(), initial.size());

    ImGuiInputTextFlags flags = ImGuiInputTextFlags_None;
    if (opts.enter_only)
        flags |= ImGuiInputTextFlags_EnterReturnsTrue;

    const bool returned = ControlPress::item(widget_name(panel, label), label.c_str(), [&](auto id) {
        return ImGui::InputTextWithHint(id, opts.hint.c_str(), buf.data(), buf.size(), flags);
    });
    const bool changed = opts.enter_only
        ? (returned || ImGui::IsItemDeactivatedAfterEdit())
        : returned;

    const std::string out = truncate_utf8(std::string_view(buf.data()), max_len);
    return {out, changed};
}

std::pair<int, bool> combo(const std::string& panel, const std::string& label,
                           int current, const std::vector<std::string>& items) {
    if (items.empty())
        return {1, false};

    const int n = static_cast<int>(items.size());
    int cur = std::max(1, std::min(n, current));
    bool changed = false;
    const char* preview = items[static_cast<std::size_t>(cur - 1)].c_str();

    if (ControlPress::item(widget_name(panel, label), label.c_str(),
                           [&](auto id) { return ImGui::BeginCombo(id, preview); })) {
        for (int i = 0; i < n; ++i) {
            ImGui::PushID(i);
            const bool selected = (cur == i + 1);
            if (ImGui::Selectable(items[static_cast<std::size_t>(i)].c_str(), selected)) {
                if (cur != i + 1) {
                    cur = i + 1;
                    changed = true;
                }
            }
            if (selected)
                ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    return {cur, changed};
}

bool selectable(const std::string& panel, const std::string& label, bool selected, bool in_table) {
    const ImGuiSelectableFlags flags =
        in_table ? ImGuiSelectableFlags_SpanAllColumns : ImGuiSelectableFlags_None;
    return ControlPress::item(widget_name(panel, label), label.c_str(),
                              [&](auto id) { return ImGui::Selectable(id, selected, flags); });
}

void progress_bar(float fraction, float width, const char* overlay) {
    caliper_host::ViewLoading::note_panel_loading_surface();
    const float clamped = std::isnan(fraction)
        ? 0.0f
        : std::max(0.0f, std::min(1.0f, fraction));
    ImGui::ProgressBar(clamped, ImVec2(width, 0.0f), overlay);
}

}  // namespace caliper_ui::controls
