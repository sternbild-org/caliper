// Analyze rectangles in their original order and keep each diagnostic once.
#include "runtime/interface_engine/ui_text_layout.h"

#include "runtime/interface_engine/ui_limits.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <utility>

namespace caliper_ui {
namespace {

bool is_all_whitespace(std::string_view s) {
    for (unsigned char c : s) {
        if (!std::isspace(c))
            return false;
    }
    return true;
}

std::string sanitize_text_label(std::string_view s) {
    std::string out;
    out.reserve(std::min<std::size_t>(s.size(), 52));
    bool prev_space = true;
    for (unsigned char c : s) {
        if (std::isspace(c)) {
            if (!prev_space && out.size() < 48) {
                out.push_back(' ');
                prev_space = true;
            }
            continue;
        }
        if (out.size() >= 48) {
            out += "...";
            return out;
        }
        out.push_back(static_cast<char>(c));
        prev_space = false;
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

void push_unique_capped(std::vector<std::string>& dst, std::string msg, std::size_t cap = 64) {
    if (msg.empty() || dst.size() >= cap)
        return;
    if (std::find(dst.begin(), dst.end(), msg) == dst.end())
        dst.push_back(std::move(msg));
}

}  // namespace

void UiTextLayout::record(
    std::string_view text,
    float x0,
    float y0,
    float x1,
    float y1,
    ImVec2 clip_min,
    ImVec2 clip_max,
    int region_id,
    bool check_vertical_clip,
    bool allow_outside_viewport) {
    if (text.empty() || is_all_whitespace(text))
        return;
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1))
        return;
    if (x1 < x0)
        std::swap(x0, x1);
    if (y1 < y0)
        std::swap(y0, y1);
    if ((x1 - x0) <= 1.0f || (y1 - y0) <= 1.0f)
        return;
    if (text_items_.size() >= 2048)
        return;
    UiTextItem item;
    item.text = sanitize_text_label(text);
    if (item.text.empty())
        return;
    item.x0 = x0;
    item.y0 = y0;
    item.x1 = x1;
    item.y1 = y1;
    item.clip_x0 = clip_min.x;
    item.clip_y0 = clip_min.y;
    item.clip_x1 = clip_max.x;
    item.clip_y1 = clip_max.y;
    item.region_id = region_id;
    item.check_vertical_clip = check_vertical_clip;
    item.allow_outside_viewport = allow_outside_viewport;
    text_items_.push_back(std::move(item));
}

void UiTextLayout::analyze(
    std::vector<std::string>& clipped_out,
    std::vector<std::string>& overlap_out) const {
    const float clip_tol = static_cast<float>(limits::kLintTextClipTolerancePx);
    const float overlap_min = static_cast<float>(limits::kLintTextOverlapRatioMin);
    constexpr float kOverlapInsetPx = 1.5f;

    auto is_outside_viewport = [](const UiTextItem& item) -> bool {
        if (!item.allow_outside_viewport)
            return false;
        if (item.clip_x1 <= item.clip_x0 || item.clip_y1 <= item.clip_y0)
            return true;
        return item.x1 <= item.clip_x0 || item.x0 >= item.clip_x1 ||
               item.y1 <= item.clip_y0 || item.y0 >= item.clip_y1;
    };

    // 1. Clipped text check.
    for (const UiTextItem& item : text_items_) {
        if ((item.x1 - item.x0) <= 1.0f || (item.y1 - item.y0) <= 1.0f)
            continue;
        if (item.clip_x1 <= item.clip_x0 || item.clip_y1 <= item.clip_y0)
            continue;
        if (is_outside_viewport(item))
            continue;
        const float left_over = item.clip_x0 - item.x0;
        const float right_over = item.x1 - item.clip_x1;
        const float top_over = item.check_vertical_clip ? (item.clip_y0 - item.y0) : 0.0f;
        const float bottom_over = item.check_vertical_clip ? (item.y1 - item.clip_y1) : 0.0f;

        float best = left_over;
        const char* edge = "left";
        if (right_over > best) {
            best = right_over;
            edge = "right";
        }
        if (top_over > best) {
            best = top_over;
            edge = "top";
        }
        if (bottom_over > best) {
            best = bottom_over;
            edge = "bottom";
        }
        if (best > clip_tol) {
            char buf[256];
            std::snprintf(buf, sizeof buf, "\"%s\" extends %.1f px past %s edge", item.text.c_str(), best, edge);
            push_unique_capped(clipped_out, buf);
        }
    }

    // 2. Overlapping text check within the same region.
    const std::size_t n = text_items_.size();
    for (std::size_t i = 0; i < n; ++i) {
        const UiTextItem& a = text_items_[i];
        if (is_outside_viewport(a))
            continue;
        const float ax0 = a.x0 + kOverlapInsetPx;
        const float ay0 = a.y0 + kOverlapInsetPx;
        const float ax1 = a.x1 - kOverlapInsetPx;
        const float ay1 = a.y1 - kOverlapInsetPx;
        const float aw = ax1 - ax0;
        const float ah = ay1 - ay0;
        if (aw <= 1.0f || ah <= 1.0f)
            continue;
        const float area_a = aw * ah;

        for (std::size_t j = i + 1; j < n; ++j) {
            const UiTextItem& b = text_items_[j];
            if (is_outside_viewport(b))
                continue;
            if (a.region_id != b.region_id)
                continue;
            // Skip drop-shadow / faux-outline duplicate draws of identical text within 2 px.
            if (a.text == b.text &&
                std::fabs(a.x0 - b.x0) <= 2.0f &&
                std::fabs(a.y0 - b.y0) <= 2.0f) {
                continue;
            }
            const float bx0 = b.x0 + kOverlapInsetPx;
            const float by0 = b.y0 + kOverlapInsetPx;
            const float bx1 = b.x1 - kOverlapInsetPx;
            const float by1 = b.y1 - kOverlapInsetPx;
            const float bw = bx1 - bx0;
            const float bh = by1 - by0;
            if (bw <= 1.0f || bh <= 1.0f)
                continue;

            const float ix0 = std::max(ax0, bx0);
            const float iy0 = std::max(ay0, by0);
            const float ix1 = std::min(ax1, bx1);
            const float iy1 = std::min(ay1, by1);
            if (ix1 <= ix0 || iy1 <= iy0)
                continue;

            const float inter_area = (ix1 - ix0) * (iy1 - iy0);
            const float min_area = std::min(area_a, bw * bh);
            if (min_area > 0.0f && (inter_area / min_area) >= overlap_min) {
                push_unique_capped(overlap_out, "\"" + a.text + "\" overlaps \"" + b.text + "\"");
            }
        }
    }
}

}  // namespace caliper_ui
