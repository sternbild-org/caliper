--!strict
-- Draws class score bars and reports the class under the pointer.
local DEFAULTS: ClassBarsDefaults = table.freeze({
    max_bars = 10,
    empty_text = "Waiting for scores",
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

local function extract_values(src: any): ({ number }?, boolean)
    if type(src) ~= "table" then
        return nil, false
    end
    if src.values ~= nil and type(src.values) == "table" then
        return src.values :: { number }, src.truncated == true
    end
    return src :: { number }, false
end

local function draw_badge_right(right_x: number, py: number, max_w: number, text: string, fg: number, border_col: number): number
    local sz = theme.small_size
    local pad_x = theme.space_1
    local shown = fit_text(text, max_w - 2 * pad_x, true, sz)
    if shown == "" then
        return 0
    end
    local tw, th = canvas.text_size(shown, { mono = true, size = sz })
    local bw = math.min(max_w, math.ceil(tw + 2 * pad_x))
    local bh = math.ceil(th + 2)
    local bx = right_x - bw
    canvas.rect_filled(bx, py, bw, bh, theme.plate)
    canvas.rect(bx, py, bw, bh, border_col, theme.rule_width)
    canvas.text(bx + pad_x, py + 1, shown, fg, { mono = true, size = sz })
    return bw
end

local function draw(
    x: number,
    y: number,
    w: number,
    h: number,
    probs_or_logits: (TensorData | { read [number]: number })?,
    opts: ClassBarsOpts?
): number?
    if not is_finite(x) or not is_finite(y) or not is_finite(w) or not is_finite(h) or w <= 4 or h <= 4 then
        return nil
    end

    local pad = theme.space_2
    local sz = theme.small_size
    local _, line_h = canvas.text_size("0", { mono = true, size = sz })
    local badge_h = math.ceil(line_h + 2)

    canvas.rect_filled(x, y, w, h, theme.deep)
    canvas.rect(x, y, w, h, theme.rule_faint, theme.rule_width)

    local vals, src_trunc = extract_values(probs_or_logits)
    local empty_text = if opts ~= nil and opts.empty_text ~= nil and opts.empty_text ~= ""
        then opts.empty_text
        else DEFAULTS.empty_text
    local retained = opts ~= nil and opts.retained == true
    local index_base = if opts ~= nil and opts.index_base == 0 then 0 else 1

    local ix = x + pad
    local iy = y + pad
    local iw = math.max(1, w - 2 * pad)
    local ih = math.max(1, h - 2 * pad)

    if vals == nil or #vals == 0 then
        if opts ~= nil and opts.title ~= nil and opts.title ~= "" and ih >= badge_h + line_h + 6 then
            local shown_t = fit_text(opts.title, iw, false, sz)
            if shown_t ~= "" then
                canvas.text(ix, iy, shown_t, theme.secondary, { mono = false, size = sz })
            end
            iy += badge_h + 2
            ih = math.max(1, ih - badge_h - 2)
        end
        local shown = fit_text(empty_text, iw, false, sz)
        if shown ~= "" then
            local tw, th = canvas.text_size(shown, { mono = false, size = sz })
            canvas.text(
                ix + math.max(0, math.floor((iw - tw) * 0.5)),
                iy + math.max(0, math.floor((ih - th) * 0.5)),
                shown,
                theme.secondary,
                { mono = false, size = sz }
            )
        end
        return nil
    end

    local total_n = #vals
    local scan_n = math.min(total_n, 4096)
    local is_trunc = src_trunc or (opts ~= nil and opts.truncated == true) or (total_n > scan_n)

    local finite_count = 0
    local nan_count = 0
    local min_v = math.huge
    local max_v = -math.huge
    local sum_v = 0.0
    local argmax_idx = 0
    local any_outside_unit = false

    for i = 1, scan_n do
        local v = vals[i]
        if type(v) == "number" and is_finite(v) then
            finite_count += 1
            sum_v += v
            if v < min_v then
                min_v = v
            end
            if v > max_v then
                max_v = v
                argmax_idx = i
            end
            if v < -1e-6 or v > 1.0 + 1e-6 then
                any_outside_unit = true
            end
        else
            nan_count += 1
        end
    end

    local is_constant = finite_count > 1 and math.abs(max_v - min_v) <= 1e-12 * math.max(1.0, math.abs(max_v))
    local use_softmax = (opts ~= nil and opts.is_logits == true)
        or (opts ~= nil and opts.is_logits == nil and (any_outside_unit or (finite_count > 1 and sum_v > 1.05)))
        or (opts == nil and (any_outside_unit or (finite_count > 1 and sum_v > 1.05)))

    local has_title = opts ~= nil and opts.title ~= nil and opts.title ~= ""
    local vertical = opts ~= nil and opts.orientation == "vertical"
    local row_h = math.max(math.ceil(line_h + 4), 16)
    local row_step = row_h + 3

    -- Reserve header row whenever title or any status badge is active
    local max_bars_opt = if opts ~= nil and opts.max_bars ~= nil and is_finite(opts.max_bars)
        then math.clamp(math.floor(opts.max_bars), 1, 24)
        else DEFAULTS.max_bars
    local tentative_body_h = ih - (badge_h + 4)
    local column_width = if opts and opts.min_bar_width and is_finite(opts.min_bar_width)
        then math.max(1, opts.min_bar_width) else line_h + theme.space_1
    local max_fit = if vertical then math.max(1, math.floor(iw / column_width))
        else math.max(1, math.floor((math.max(row_h, tentative_body_h) + 3) / row_step))
    local k_bars = math.min(total_n, max_bars_opt, max_fit)
    local oversized = total_n > k_bars or is_trunc
    local need_header = has_title or retained or (nan_count > 0) or is_constant or oversized

    if need_header and ih >= badge_h + row_h + 4 then
        local right_x = ix + iw
        if retained then
            local dw = draw_badge_right(right_x, iy, math.max(0, right_x - ix), "Retained", theme.status_wait, theme.rule)
            if dw > 0 then
                right_x -= (dw + theme.space_1)
            end
        end
        if nan_count > 0 then
            local dw = draw_badge_right(right_x, iy, math.max(0, right_x - ix), "NaN", theme.warning, theme.warning)
            if dw > 0 then
                right_x -= (dw + theme.space_1)
            end
        end
        if oversized then
            local tag = string.format("Top %d of %d", k_bars, total_n)
            local dw = draw_badge_right(right_x, iy, math.max(0, right_x - ix), tag, theme.secondary, theme.rule)
            if dw > 0 then
                right_x -= (dw + theme.space_1)
            end
        elseif is_constant then
            local dw = draw_badge_right(right_x, iy, math.max(0, right_x - ix), "Uniform", theme.secondary, theme.rule)
            if dw > 0 then
                right_x -= (dw + theme.space_1)
            end
        end
        if has_title and opts ~= nil and opts.title ~= nil then
            local title_w = math.max(0, right_x - ix)
            local shown = fit_text(opts.title, title_w, false, sz)
            if shown ~= "" then
                canvas.text(ix, iy + 1, shown, theme.secondary, { mono = false, size = sz })
            end
        end
        iy += badge_h + 4
        ih = math.max(1, ih - badge_h - 4)
    end

    if finite_count == 0 then
        local shown = fit_text("Non-finite scores", iw, false, sz)
        if shown ~= "" then
            local tw, th = canvas.text_size(shown, { mono = false, size = sz })
            canvas.text(
                ix + math.max(0, math.floor((iw - tw) * 0.5)),
                iy + math.max(0, math.floor((ih - th) * 0.5)),
                shown,
                theme.warning,
                { mono = false, size = sz }
            )
        end
        return nil
    end

    local softmax_denom = 1.0
    if use_softmax then
        local denom = 0.0
        for i = 1, scan_n do
            local v = vals[i]
            if type(v) == "number" and is_finite(v) then
                denom += math.exp(math.clamp(v - max_v, -60.0, 0.0))
            end
        end
        softmax_denom = if denom > 0 and is_finite(denom) then denom else 1.0
    end

    local function score_of(raw_v: any): (number, boolean)
        if type(raw_v) ~= "number" or not is_finite(raw_v) then
            return 0.0, true
        end
        if use_softmax then
            return math.exp(math.clamp(raw_v - max_v, -60.0, 0.0)) / softmax_denom, false
        end
        return math.clamp(raw_v, 0.0, 1.0), false
    end

    -- Choose indices to render (direct order if all fit; Top-K descending if oversized)
    local indices: { number } = {}
    local body_fit = if vertical then max_fit else math.max(1, math.floor((ih + 3) / row_step))
    local show_k = math.min(scan_n, max_bars_opt, body_fit)

    if total_n <= show_k then
        for i = 1, scan_n do
            table.insert(indices, i)
        end
    else
        local top_scores: { number } = {}
        for i = 1, scan_n do
            local sc, is_n = score_of(vals[i])
            local sort_sc = if is_n then -1.0 else sc
            local cur_len = #indices
            if cur_len < show_k or sort_sc > top_scores[cur_len] then
                local pos = cur_len + 1
                while pos > 1 and sort_sc > top_scores[pos - 1] do
                    pos -= 1
                end
                table.insert(indices, pos, i)
                table.insert(top_scores, pos, sort_sc)
                if #indices > show_k then
                    table.remove(indices)
                    table.remove(top_scores)
                end
            end
        end
    end

    local true_idx: number? = if opts ~= nil and opts.true_class ~= nil and is_finite(opts.true_class)
        then (math.round(opts.true_class) + (if index_base == 0 then 1 else 0))
        else nil
    local pred_idx: number? = if opts ~= nil and opts.pred_class ~= nil and is_finite(opts.pred_class)
        then (math.round(opts.pred_class) + (if index_base == 0 then 1 else 0))
        else (if argmax_idx > 0 and not is_constant then argmax_idx else nil)

    local show_values = if opts ~= nil and opts.show_values ~= nil then opts.show_values else true
    local label_w = math.clamp(math.floor(iw * 0.26), 34, 96)
    local val_w = if show_values then math.clamp(math.floor(iw * 0.22), 44, 62) else 0
    local gap = theme.space_1 + 2
    local bar_w = math.max(12, iw - label_w - gap - (if show_values then (gap + val_w) else 0))

    local lp = canvas.local_pointer()
    local hovered_result: number? = nil
    local cy = iy

    if vertical then
        local step = iw / math.max(1, #indices)
        local chart_h = math.max(1, ih - line_h - theme.space_1)
        for col, idx in indices do
            local bx = ix + (col - 1) * step
            local bw = math.max(1, step - theme.space_1)
            local sc, is_n = score_of(vals[idx])
            local hovered = lp.hovered and lp.x >= bx and lp.x < bx + step and lp.y >= iy and lp.y < iy + ih
            local color = if idx == pred_idx then theme.accent else theme.series_color(idx)
            if idx == true_idx then color = theme.status_run
            elseif idx == pred_idx and true_idx ~= nil then color = theme.warning end
            if retained then color = theme.with_alpha(color, 150) end
            canvas.rect_filled(bx, iy, bw, chart_h, theme.plate)
            if is_n then canvas.rect(bx, iy, bw, chart_h, theme.warning, theme.rule_width)
            else canvas.rect_filled(bx, iy + chart_h * (1 - sc), bw, chart_h * sc, color) end
            local label = if opts and opts.labels and opts.labels[idx] then opts.labels[idx]
                else tostring(if index_base == 0 then idx - 1 else idx)
            local shown = fit_text(label, bw, false, sz)
            canvas.text(bx + bw / 2, iy + chart_h + theme.space_1, shown, theme.secondary, { size = sz, align_x = 0.5 })
            if hovered then
                hovered_result = if index_base == 0 then idx - 1 else idx
                ui.tooltip(label .. ": " .. (if is_n then "NaN" else string.format("%.1f%%", sc * 100)))
            end
        end
        return hovered_result
    end

    for r = 1, #indices do
        local idx = indices[r]
        if cy + row_h > iy + ih + 1 then
            break
        end
        local sc, is_n = score_of(vals[idx])
        local is_true = true_idx ~= nil and idx == true_idx
        local is_pred = pred_idx ~= nil and idx == pred_idx

        local hovered = lp.hovered and lp.x >= ix and lp.x < ix + iw and lp.y >= cy and lp.y < cy + row_h
        if hovered then
            canvas.rect_filled(ix, cy, iw, row_h, theme.plate_hover)
            hovered_result = if index_base == 0 then (idx - 1) else idx
        end

        local lbl_raw = if opts ~= nil and opts.labels ~= nil and opts.labels[idx] ~= nil
            then opts.labels[idx]
            else tostring(if index_base == 0 then (idx - 1) else idx)
        local lbl_x = ix + (if is_true then 5 else 1)
        if is_true then
            canvas.rect_filled(ix, cy + 2, 3, row_h - 4, theme.status_run)
        end
        local shown_lbl = fit_text(lbl_raw, math.max(0, label_w - (lbl_x - ix)), false, sz)
        local txt_y = cy + math.floor((row_h - line_h) * 0.5)
        local lbl_col = if is_true or is_pred or hovered then theme.text else theme.secondary
        if shown_lbl ~= "" then
            canvas.text(lbl_x, txt_y, shown_lbl, lbl_col, { mono = false, size = sz })
        end

        local bx = ix + label_w + gap
        local by = cy + 2
        local bh = math.max(4, row_h - 4)
        canvas.rect_filled(bx, by, bar_w, bh, theme.plate)
        if is_n then
            canvas.rect(bx, by, bar_w, bh, theme.warning, theme.rule_width)
        else
            local fill_w = math.floor(bar_w * math.clamp(sc, 0.0, 1.0))
            if fill_w > 0 then
                local bar_col = theme.with_alpha(theme.line, 130)
                if is_pred and is_true then
                    bar_col = theme.status_run
                elseif is_pred and true_idx ~= nil then
                    bar_col = theme.warning
                elseif is_pred then
                    bar_col = theme.accent
                elseif is_true then
                    bar_col = theme.status_run
                end
                if retained then
                    bar_col = theme.with_alpha(bar_col, 150)
                end
                canvas.rect_filled(bx, by, fill_w, bh, bar_col)
            end
            canvas.rect(bx, by, bar_w, bh, theme.rule_faint, theme.rule_width)
        end

        if show_values then
            local vx = bx + bar_w + gap
            local v_txt = if is_n then "NaN" else string.format("%.1f%%", sc * 100.0)
            local shown_v = fit_text(v_txt, val_w, true, sz)
            if shown_v ~= "" then
                local tw, _ = canvas.text_size(shown_v, { mono = true, size = sz })
                local v_col = if is_n then theme.warning elseif is_pred or hovered then theme.text else theme.secondary
                canvas.text(vx + math.max(0, val_w - tw), txt_y, shown_v, v_col, { mono = true, size = sz })
            end
        end

        cy += row_step
    end

    return hovered_result
end

local M: ClassBarsModule = table.freeze({
    DEFAULTS = DEFAULTS,
    draw = draw,
})

return M
