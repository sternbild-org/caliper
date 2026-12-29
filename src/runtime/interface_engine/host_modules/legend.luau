--!strict
-- Draws series legends and reports the selected item key.
local DEFAULTS: LegendDefaults = table.freeze({
    max_items = 10,
    swatch_size = 8,
    empty_text = "No series",
})

local function is_finite(v: number): boolean
    return v == v and math.abs(v) < math.huge
end

local function fit_text(text: string, max_w: number, mono: boolean, sz: number): string
    if text == "" or max_w <= 1 then
        return ""
    end
    local opts: CanvasTextOpts = { mono = mono, size = sz }
    local tw, _ = canvas.text_size(text, opts)
    if tw <= max_w + 0.5 then
        return text
    end
    local ew, _ = canvas.text_size("...", opts)
    if ew > max_w + 0.5 then
        return ""
    end
    local cuts: { number } = {}
    local n = #text
    for i = 1, n - 1 do
        local nb = string.byte(text, i + 1)
        local cb = string.byte(text, i)
        if nb ~= nil and bit32.band(nb, 192) ~= 128 and cb ~= 32 then
            table.insert(cuts, i)
        end
    end
    local lo = 0
    local hi = #cuts
    while lo < hi do
        local mid = math.floor((lo + hi + 1) / 2)
        local cand = string.sub(text, 1, cuts[mid]) .. "..."
        local cw, _ = canvas.text_size(cand, opts)
        if cw <= max_w + 0.5 then
            lo = mid
        else
            hi = mid - 1
        end
    end
    if lo == 0 then
        return "..."
    end
    return string.sub(text, 1, cuts[lo]) .. "..."
end

local function draw(
    x: number,
    y: number,
    w: number,
    items: { read [number]: LegendItem }?,
    opts: LegendOpts?
): string?
    if not is_finite(x) or not is_finite(y) or not is_finite(w) or w <= 4 then
        return nil
    end

    local sz = theme.small_size
    local _, line_h = canvas.text_size("Ag", { mono = false, size = sz })
    local row_h = math.max(math.ceil(line_h + 6), 18)
    local empty_text = if opts ~= nil and opts.empty_text ~= nil and opts.empty_text ~= ""
        then opts.empty_text
        else DEFAULTS.empty_text

    if items == nil or #items == 0 then
        local shown = fit_text(empty_text, w - 2 * theme.space_2, false, sz)
        local tw, _ = canvas.text_size(shown, { mono = false, size = sz })
        local pill_w = math.min(w, math.max(48, math.ceil(tw + 2 * theme.space_2)))
        canvas.rect_filled(x, y, pill_w, row_h, theme.deep)
        canvas.rect(x, y, pill_w, row_h, theme.rule_faint, theme.rule_width)
        if shown ~= "" then
            canvas.text(
                x + theme.space_2,
                y + math.floor((row_h - line_h) * 0.5),
                shown,
                theme.secondary,
                { mono = false, size = sz }
            )
        end
        return nil
    end

    local total = #items
    local vertical = opts ~= nil and opts.orientation == "vertical"
    local max_items = if opts ~= nil and opts.max_items ~= nil and is_finite(opts.max_items)
        then math.clamp(math.floor(opts.max_items), 1, 64)
        else DEFAULTS.max_items
    local sw = if opts ~= nil and opts.swatch_size ~= nil and is_finite(opts.swatch_size)
        then math.clamp(math.floor(opts.swatch_size), 5, 14)
        else DEFAULTS.swatch_size
    local active_key = if opts ~= nil then opts.active_key else nil
    local on_click_only = opts ~= nil and opts.on_click_only == true
    local max_h: number? = if opts ~= nil and opts.max_height ~= nil and is_finite(opts.max_height)
        then math.max(row_h, opts.max_height)
        else nil

    local lp = canvas.local_pointer()
    local pad_x = theme.space_1 + 2
    local gap = theme.space_1
    local result_key: string? = nil

    if vertical then
        local max_rows = max_items
        if max_h ~= nil then
            local fit_rows = math.max(1, math.floor((max_h + 2) / (row_h + 2)))
            max_rows = math.min(max_rows, fit_rows)
        end
        local overflow = total > max_rows
        local shown_count = if overflow then math.max(0, max_rows - 1) else total
        if overflow and shown_count == 0 and total > 0 then
            shown_count = 0
        end

        local cy = y
        for i = 1, shown_count do
            local item = items[i]
            local raw_label = if type(item.label) == "string" and item.label ~= "" then item.label else "(unnamed)"
            local item_key = if item.key ~= nil and item.key ~= "" then item.key else raw_label
            local base_col = if item.color ~= nil and is_finite(item.color) then item.color else theme.series_color(i)
            local sw_col = if item.muted == true then theme.with_alpha(base_col, 110) else base_col

            local hovered = lp.hovered and lp.x >= x and lp.x < x + w and lp.y >= cy and lp.y < cy + row_h
            local is_active = item.active == true or (active_key ~= nil and active_key == item_key)
            if hovered then
                canvas.rect_filled(x, cy, w, row_h, theme.plate_hover)
                canvas.rect(x, cy, w, row_h, theme.rule, theme.rule_width)
                if (not on_click_only) or lp.clicked then
                    result_key = item_key
                end
            elseif is_active then
                canvas.rect_filled(x, cy, w, row_h, theme.plate)
                canvas.rect(x, cy, w, row_h, theme.rule_faint, theme.rule_width)
            end

            local sw_y = cy + math.floor((row_h - sw) * 0.5)
            canvas.rect_filled(x + pad_x, sw_y, sw, sw, sw_col)

            local val_str = if item.value ~= nil then item.value else ""
            local val_w = 0
            local shown_val = ""
            if val_str ~= "" then
                local max_vw = math.floor(w * 0.36)
                shown_val = fit_text(val_str, max_vw, true, sz)
                if shown_val ~= "" then
                    local vw, _ = canvas.text_size(shown_val, { mono = true, size = sz })
                    val_w = math.ceil(vw) + theme.space_2
                end
            end

            local lbl_x = x + pad_x + sw + theme.space_1 + 2
            local lbl_max_w = math.max(0, x + w - pad_x - val_w - lbl_x)
            local shown_lbl = fit_text(raw_label, lbl_max_w, false, sz)
            local txt_y = cy + math.floor((row_h - line_h) * 0.5)
            local lbl_col = if hovered or is_active then theme.text elseif item.muted == true then theme.faint else theme.secondary
            if shown_lbl ~= "" then
                canvas.text(lbl_x, txt_y, shown_lbl, lbl_col, { mono = false, size = sz })
            end
            if shown_val ~= "" then
                local vw, _ = canvas.text_size(shown_val, { mono = true, size = sz })
                canvas.text(x + w - pad_x - vw, txt_y, shown_val, theme.text, { mono = true, size = sz })
            end
            cy += row_h + 2
        end

        local hidden = total - shown_count
        if hidden > 0 then
            local more_txt = fit_text(string.format("+%d more", hidden), w - 2 * pad_x, true, sz)
            if more_txt ~= "" then
                local tw, _ = canvas.text_size(more_txt, { mono = true, size = sz })
                local pill_w = math.min(w, math.ceil(tw + 2 * pad_x))
                canvas.rect_filled(x, cy, pill_w, row_h, theme.plate)
                canvas.rect(x, cy, pill_w, row_h, theme.rule_faint, theme.rule_width)
                canvas.text(x + pad_x, cy + math.floor((row_h - line_h) * 0.5), more_txt, theme.secondary, { mono = true, size = sz })
            end
        end
        return result_key
    end

    -- Horizontal flowing chips with strict right-edge and max_height bounds + "+N more" badge
    local limit_count = math.min(total, max_items)
    local cx = x
    local cy = y
    local drawn_count = 0
    local max_chip_w = math.min(w, math.max(76, math.floor(w * 0.45)))

    local function more_badge_width(rem: number): number
        local txt = string.format("+%d more", rem)
        local tw, _ = canvas.text_size(txt, { mono = true, size = sz })
        return math.min(w, math.ceil(tw + 2 * pad_x))
    end

    for i = 1, limit_count do
        local item = items[i]
        local raw_label = if type(item.label) == "string" and item.label ~= "" then item.label else "(unnamed)"
        local item_key = if item.key ~= nil and item.key ~= "" then item.key else raw_label
        local text_disp = if item.value ~= nil and item.value ~= "" then (raw_label .. " " .. item.value) else raw_label
        local inner_budget = math.max(12, max_chip_w - 2 * pad_x - sw - theme.space_1 - 2)
        local shown_lbl = fit_text(text_disp, inner_budget, false, sz)
        local tw, _ = canvas.text_size(shown_lbl, { mono = false, size = sz })
        local chip_w = math.min(w, math.ceil(2 * pad_x + sw + theme.space_1 + 2 + tw))

        local remaining_after = total - i
        local need_more_here = remaining_after > 0 and i == limit_count
        local reserve_w = if need_more_here then (more_badge_width(remaining_after) + gap) else 0

        if cx > x and cx + chip_w + reserve_w > x + w then
            local next_y = cy + row_h + 4
            if max_h ~= nil and next_y + row_h > y + max_h then
                break
            end
            cx = x
            cy = next_y
        end

        -- Check if placing this chip leaves room for "+N more" on the last permitted line
        if max_h ~= nil and remaining_after > 0 then
            local on_last_row = (cy + row_h + 4 + row_h > y + max_h)
            if on_last_row then
                local need_w = more_badge_width(remaining_after) + gap
                if cx + chip_w + need_w > x + w then
                    break
                end
            end
        end

        local base_col = if item.color ~= nil and is_finite(item.color) then item.color else theme.series_color(i)
        local sw_col = if item.muted == true then theme.with_alpha(base_col, 110) else base_col
        local hovered = lp.hovered and lp.x >= cx and lp.x < cx + chip_w and lp.y >= cy and lp.y < cy + row_h
        local is_active = item.active == true or (active_key ~= nil and active_key == item_key)

        if hovered then
            canvas.rect_filled(cx, cy, chip_w, row_h, theme.plate_hover)
            canvas.rect(cx, cy, chip_w, row_h, theme.rule, theme.rule_width)
            if (not on_click_only) or lp.clicked then
                result_key = item_key
            end
        elseif is_active then
            canvas.rect_filled(cx, cy, chip_w, row_h, theme.plate)
            canvas.rect(cx, cy, chip_w, row_h, theme.rule_faint, theme.rule_width)
        else
            canvas.rect_filled(cx, cy, chip_w, row_h, theme.deep)
            canvas.rect(cx, cy, chip_w, row_h, theme.rule_faint, theme.rule_width)
        end

        canvas.rect_filled(cx + pad_x, cy + math.floor((row_h - sw) * 0.5), sw, sw, sw_col)
        if shown_lbl ~= "" then
            local lbl_col = if hovered or is_active then theme.text elseif item.muted == true then theme.faint else theme.secondary
            canvas.text(
                cx + pad_x + sw + theme.space_1 + 2,
                cy + math.floor((row_h - line_h) * 0.5),
                shown_lbl,
                lbl_col,
                { mono = false, size = sz }
            )
        end

        cx += chip_w + gap
        drawn_count += 1
    end

    local hidden = total - drawn_count
    if hidden > 0 then
        local more_raw = string.format("+%d more", hidden)
        local bw = more_badge_width(hidden)
        if cx > x and cx + bw > x + w then
            local next_y = cy + row_h + 4
            if max_h == nil or next_y + row_h <= y + max_h then
                cx = x
                cy = next_y
            else
                bw = math.max(0, x + w - cx)
            end
        end
        local shown = fit_text(more_raw, bw - 2 * pad_x, true, sz)
        if shown ~= "" and bw >= 20 then
            canvas.rect_filled(cx, cy, bw, row_h, theme.plate)
            canvas.rect(cx, cy, bw, row_h, theme.rule_faint, theme.rule_width)
            canvas.text(cx + pad_x, cy + math.floor((row_h - line_h) * 0.5), shown, theme.secondary, { mono = true, size = sz })
        end
    end

    return result_key
end

local M: LegendModule = table.freeze({
    DEFAULTS = DEFAULTS,
    draw = draw,
})

return M
