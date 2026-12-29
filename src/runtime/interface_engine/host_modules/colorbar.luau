--!strict
-- Draws color scales with range labels and data status marks.
local DEFAULTS: ColorbarDefaults = table.freeze({
    steps = 32,
    max_ticks = 4,
    default_colormap = "viridis",
})

local VALID_COLORMAPS: { read [string]: boolean } = table.freeze({
    viridis = true,
    magma = true,
    rdbu = true,
    greys = true,
    cividis = true,
    inferno = true,
    plasma = true,
    turbo = true,
    twilight = true,
    coolwarm = true,
    batlow = true,
    vik = true,
    roma = true,
    oslo = true,
    lajolla = true,
    berlin = true,
} :: { [string]: boolean })

local function is_finite(v: number): boolean
    return v == v and math.abs(v) < math.huge
end

local function is_constant_span(lo: number, hi: number): boolean
    local span = hi - lo
    if not is_finite(span) then
        return false
    end
    local scale = math.max(1.0, math.max(math.abs(lo), math.abs(hi)))
    return math.abs(span) <= 1e-12 * scale
end

local function norm_in_span(v: number, lo: number, hi: number): number
    local span = hi - lo
    local u: number
    if is_finite(span) and span ~= 0 then
        local dv = v - lo
        if is_finite(dv) then
            u = dv / span
        else
            u = (0.5 * v - 0.5 * lo) / (0.5 * span)
        end
    else
        local half_lo = 0.5 * lo
        local half_hi = 0.5 * hi
        local half_span = half_hi - half_lo
        if not is_finite(half_span) or half_span == 0 then
            return 0.5
        end
        u = (0.5 * v - half_lo) / half_span
    end
    if not is_finite(u) then
        return 0.5
    end
    return math.clamp(u, 0.0, 1.0)
end

local function resolve_cmap(name: string?): string
    if name ~= nil and VALID_COLORMAPS[name] == true then
        return name
    end
    return DEFAULTS.default_colormap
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

local function draw_hatch(x: number, y: number, w: number, h: number, col: number): ()
    if w <= 2 or h <= 2 then
        return
    end
    local step = 8
    local d = -h
    while d < w + h do
        local x0 = x + d
        local y0 = y
        local x1 = x + d + h
        local y1 = y + h
        if x0 < x then
            y0 += (x - x0)
            x0 = x
        end
        if x1 > x + w then
            y1 -= (x1 - (x + w))
            x1 = x + w
        end
        if x1 > x0 and y1 > y0 then
            canvas.line(x0, y0, x1, y1, col, theme.rule_width)
        end
        d += step
    end
end

local function draw_pill(px: number, py: number, max_w: number, text: string, fg: number, border_col: number): number
    local sz = theme.small_size
    local pad_x = theme.space_1
    local shown = fit_text(text, max_w - 2 * pad_x, true, sz)
    if shown == "" then
        return 0
    end
    local tw, th = canvas.text_size(shown, { mono = true, size = sz })
    local bw = math.min(max_w, math.ceil(tw + 2 * pad_x))
    local bh = math.ceil(th + 2)
    canvas.rect_filled(px, py, bw, bh, theme.plate)
    canvas.rect(px, py, bw, bh, border_col, theme.rule_width)
    canvas.text(px + pad_x, py + 1, shown, fg, { mono = true, size = sz })
    return bw
end

local function draw(
    x: number,
    y: number,
    w: number,
    h: number,
    cmap: string,
    lo: number,
    hi: number,
    opts: ColorbarOpts?
): ()
    if not is_finite(x) or not is_finite(y) or not is_finite(w) or not is_finite(h) or w <= 2 or h <= 2 then
        return
    end

    local sz = theme.small_size
    local _, line_h = canvas.text_size("0", { mono = true, size = sz })
    local badge_h = math.ceil(line_h + 2)
    local horiz = if opts ~= nil and opts.orientation == "horizontal"
        then true
        elseif opts ~= nil and opts.orientation == "vertical" then false
        else (w > h * 1.4)
    local show_labels = if opts ~= nil and opts.show_labels ~= nil then opts.show_labels else true
    local steps = if opts ~= nil and opts.steps ~= nil and is_finite(opts.steps)
        then math.clamp(math.floor(opts.steps), 4, 64)
        else DEFAULTS.steps
    local max_ticks = if opts ~= nil and opts.max_ticks ~= nil and is_finite(opts.max_ticks)
        then math.clamp(math.floor(opts.max_ticks), 2, 8)
        else DEFAULTS.max_ticks

    local is_empty = opts ~= nil and opts.empty == true
    local is_nan = (not is_empty) and ((not is_finite(lo)) or (not is_finite(hi)))
    local has_nan_badge = is_nan or (opts ~= nil and opts.has_nan == true)
    local is_const = (not is_empty) and (not is_nan) and is_constant_span(lo, hi)
    local is_trunc = opts ~= nil and opts.truncated == true
    local safe_cmap = resolve_cmap(cmap)

    local ix = x
    local iy = y
    local iw = w
    local ih = h

    -- Optional top header for title (and right-aligned badges when horizontal)
    local has_title = opts ~= nil and opts.label ~= nil and opts.label ~= ""
    local badges_in_header = horiz and (has_nan_badge or is_trunc)
    if (has_title or badges_in_header) and ih >= badge_h + 12 then
        local right_cursor = ix + iw
        if badges_in_header then
            if is_trunc then
                local tw_t, _ = canvas.text_size("Truncated", { mono = true, size = sz })
                local pill_w = math.min(math.floor(iw * 0.48), math.ceil(tw_t + 2 * theme.space_1))
                local drawn = draw_pill(right_cursor - pill_w, iy, pill_w, "Truncated", theme.accent, theme.rule)
                if drawn > 0 then
                    right_cursor -= (drawn + theme.space_1)
                end
            end
            if has_nan_badge then
                local tw_n, _ = canvas.text_size("NaN", { mono = true, size = sz })
                local pill_w = math.min(math.max(0, right_cursor - ix), math.ceil(tw_n + 2 * theme.space_1))
                local drawn = draw_pill(right_cursor - pill_w, iy, pill_w, "NaN", theme.warning, theme.warning)
                if drawn > 0 then
                    right_cursor -= (drawn + theme.space_1)
                end
            end
        end
        if has_title and opts ~= nil and opts.label ~= nil then
            local title_w = math.max(0, right_cursor - ix)
            local shown = fit_text(opts.label, title_w, false, sz)
            if shown ~= "" then
                canvas.text(ix, iy + 1, shown, theme.secondary, { mono = false, size = sz })
            end
        end
        iy += badge_h + theme.space_1
        ih = math.max(1, ih - badge_h - theme.space_1)
    end

    -- For vertical orientation, reserve bottom badge strip if needed so badges never collide with ticks
    if (not horiz) and (has_nan_badge or is_trunc) and ih >= badge_h + 14 then
        local footer_y = iy + ih - badge_h
        local bx = ix
        local rem = iw
        if has_nan_badge and rem >= 24 then
            local drawn = draw_pill(bx, footer_y, rem, "NaN", theme.warning, theme.warning)
            if drawn > 0 then
                bx += drawn + theme.space_1
                rem = math.max(0, rem - drawn - theme.space_1)
            end
        end
        if is_trunc and rem >= 24 then
            local lbl = if rem >= 66 then "Truncated" else "Trunc"
            draw_pill(bx, footer_y, rem, lbl, theme.accent, theme.rule)
        end
        ih = math.max(1, ih - badge_h - theme.space_1)
    end

    -- Empty state
    if is_empty then
        local bar_h: number
        local bar_w: number
        if horiz then
            local hi_h = math.min(20, ih)
            local lo_h = math.min(8, hi_h)
            bar_h = math.clamp(math.floor(ih * 0.55), lo_h, hi_h)
            bar_w = iw
        else
            local hi_w = math.min(18, iw)
            local lo_w = math.min(10, hi_w)
            bar_w = math.clamp(math.floor(iw * 0.28), lo_w, hi_w)
            bar_h = ih
        end
        canvas.rect_filled(ix, iy, bar_w, bar_h, theme.deep)
        draw_hatch(ix, iy, bar_w, bar_h, theme.rule_faint)
        canvas.rect(ix, iy, bar_w, bar_h, theme.rule, theme.rule_width)
        if show_labels then
            if horiz then
                local lbl_y = if ih >= bar_h + line_h + 3 then (iy + bar_h + 3) else (iy + math.floor((bar_h - line_h) * 0.5))
                local shown = fit_text("No data", iw - 4, false, sz)
                if shown ~= "" then
                    local tw, _ = canvas.text_size(shown, { mono = false, size = sz })
                    canvas.text(ix + math.max(2, math.floor((iw - tw) * 0.5)), lbl_y, shown, theme.secondary, { mono = false, size = sz })
                end
            else
                local tx = ix + bar_w + theme.space_1
                local max_lw = math.max(0, ix + iw - tx)
                local shown = fit_text("No data", max_lw, false, sz)
                if shown ~= "" then
                    local ty = iy + math.max(0, math.floor((ih - line_h) * 0.5))
                    canvas.text(tx, ty, shown, theme.secondary, { mono = false, size = sz })
                end
            end
        end
        return
    end

    -- Determine strip geometry inside (ix, iy, iw, ih)
    local bar_x = ix
    local bar_y = iy
    local bar_w = iw
    local bar_h = ih
    if horiz then
        if show_labels and ih >= line_h + 12 then
            bar_h = math.clamp(math.floor(ih - line_h - theme.space_1 - 2), 8, math.min(20, math.max(8, ih - line_h - 4)))
        else
            bar_h = math.min(ih, 20)
        end
    else
        if show_labels and iw >= 36 then
            bar_w = math.clamp(math.floor(iw * 0.28), 10, 18)
        else
            bar_w = math.min(iw, 18)
        end
    end

    -- Fill strip according to data state
    if is_nan then
        canvas.rect_filled(bar_x, bar_y, bar_w, bar_h, theme.plate)
        draw_hatch(bar_x, bar_y, bar_w, bar_h, theme.rule)
        canvas.rect(bar_x, bar_y, bar_w, bar_h, theme.warning, theme.rule_width)
    elseif is_const then
        canvas.rect_filled(bar_x, bar_y, bar_w, bar_h, theme.colormap(safe_cmap, 0.5))
        canvas.rect(bar_x, bar_y, bar_w, bar_h, theme.rule, theme.rule_width)
    else
        if horiz then
            for i = 0, steps - 1 do
                local x0 = math.floor(bar_x + (i * bar_w) / steps)
                local x1 = math.floor(bar_x + ((i + 1) * bar_w) / steps)
                if x1 > x0 then
                    local t = if steps > 1 then (i / (steps - 1)) else 0.5
                    canvas.rect_filled(x0, bar_y, x1 - x0, bar_h, theme.colormap(safe_cmap, t))
                end
            end
        else
            for i = 0, steps - 1 do
                local y0 = math.floor(bar_y + (i * bar_h) / steps)
                local y1 = math.floor(bar_y + ((i + 1) * bar_h) / steps)
                if y1 > y0 then
                    local t = if steps > 1 then (1.0 - i / (steps - 1)) else 0.5
                    canvas.rect_filled(bar_x, y0, bar_w, y1 - y0, theme.colormap(safe_cmap, t))
                end
            end
        end
        canvas.rect(bar_x, bar_y, bar_w, bar_h, theme.rule, theme.rule_width)
    end

    if not show_labels then
        return
    end

    -- Draw ticks / labels using axis.ticks and axis.format_tick strictly inside remaining box
    if horiz then
        local tick_y = bar_y + bar_h
        local lbl_y = tick_y + 3
        if lbl_y + line_h > iy + ih + 1 then
            return
        end
        if is_nan then
            local shown = fit_text("Non-finite", iw, false, sz)
            if shown ~= "" then
                local tw, _ = canvas.text_size(shown, { mono = false, size = sz })
                canvas.text(ix + math.max(0, math.floor((iw - tw) * 0.5)), lbl_y, shown, theme.warning, { mono = false, size = sz })
            end
        elseif is_const then
            local cx = bar_x + bar_w * 0.5
            canvas.line(cx, tick_y, cx, tick_y + 2, theme.rule, theme.rule_width)
            local txt = fit_text(axis.format_tick(lo), iw, true, sz)
            if txt ~= "" then
                local tw, _ = canvas.text_size(txt, { mono = true, size = sz })
                local lx = math.clamp(math.floor(cx - tw * 0.5), ix, math.max(ix, ix + iw - tw))
                canvas.text(lx, lbl_y, txt, theme.secondary, { mono = true, size = sz })
            end
        else
            local tvals = axis.ticks(lo, hi, max_ticks)
            local last_right = ix - theme.space_2 - 1
            for i = 1, #tvals do
                local v = tvals[i]
                local u = norm_in_span(v, lo, hi)
                local px = bar_x + u * bar_w
                canvas.line(px, tick_y, px, tick_y + 2, theme.rule, theme.rule_width)
                local txt = fit_text(axis.format_tick(v), iw, true, sz)
                if txt ~= "" then
                    local tw, _ = canvas.text_size(txt, { mono = true, size = sz })
                    local lx = math.clamp(math.floor(px - tw * 0.5), ix, math.max(ix, ix + iw - tw))
                    if lx >= last_right + theme.space_2 and lx + tw <= ix + iw + 0.5 then
                        canvas.text(lx, lbl_y, txt, theme.secondary, { mono = true, size = sz })
                        last_right = lx + tw
                    end
                end
            end
        end
    else
        local tick_x = bar_x + bar_w
        local lbl_x = tick_x + theme.space_1 + 2
        local max_lw = math.max(0, ix + iw - lbl_x)
        if max_lw <= 4 then
            return
        end
        if is_nan then
            local shown = fit_text("NaN", max_lw, true, sz)
            if shown ~= "" then
                local ty = bar_y + math.max(0, math.floor((bar_h - line_h) * 0.5))
                canvas.text(lbl_x, ty, shown, theme.warning, { mono = true, size = sz })
            end
        elseif is_const then
            local cy = bar_y + bar_h * 0.5
            canvas.line(tick_x, cy, tick_x + theme.space_1, cy, theme.rule, theme.rule_width)
            local shown = fit_text(axis.format_tick(lo), max_lw, true, sz)
            if shown ~= "" then
                local ty = math.clamp(math.floor(cy - line_h * 0.5), bar_y, math.max(bar_y, bar_y + bar_h - line_h))
                canvas.text(lbl_x, ty, shown, theme.secondary, { mono = true, size = sz })
            end
        else
            local tvals = axis.ticks(lo, hi, max_ticks)
            local min_vgap = line_h + 2
            local placed_ys: { number } = {}
            for i = 1, #tvals do
                local v = tvals[i]
                local u = norm_in_span(v, lo, hi)
                local py = bar_y + (1.0 - u) * bar_h
                canvas.line(tick_x, py, tick_x + theme.space_1, py, theme.rule, theme.rule_width)
                local shown = fit_text(axis.format_tick(v), max_lw, true, sz)
                if shown ~= "" then
                    local ty = math.clamp(math.floor(py - line_h * 0.5), bar_y, math.max(bar_y, bar_y + bar_h - line_h))
                    local collides = false
                    for j = 1, #placed_ys do
                        if math.abs(ty - placed_ys[j]) < min_vgap then
                            collides = true
                            break
                        end
                    end
                    if not collides then
                        canvas.text(lbl_x, ty, shown, theme.secondary, { mono = true, size = sz })
                        table.insert(placed_ys, ty)
                    end
                end
            end
        end
    end
end

local M: ColorbarModule = table.freeze({
    DEFAULTS = DEFAULTS,
    draw = draw,
})

return M
