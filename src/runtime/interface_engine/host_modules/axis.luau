--!strict
-- Draws numeric axes and formats their ticks for canvas views.
local DEFAULTS: AxisDefaults = table.freeze({
    max_ticks = 5,
    min_ticks = 2,
    max_ticks_cap = 16,
})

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

local function format_tick(v: number): string
    if v ~= v then
        return "NaN"
    end
    if v == math.huge then
        return "+Inf"
    end
    if v == -math.huge then
        return "-Inf"
    end
    if v == 0 or math.abs(v) < 1e-12 then
        return "0"
    end
    local av = math.abs(v)
    if av >= 1e4 or av < 1e-3 then
        local s = string.format("%.2e", v)
        s = string.gsub(s, "0+e", "e")
        s = string.gsub(s, "%.e", "e")
        s = string.gsub(s, "e%+0*", "e")
        s = string.gsub(s, "e%-0*", "e-")
        return s
    end
    local rounded = math.round(v)
    if math.abs(v - rounded) <= 1e-9 * math.max(1.0, av) then
        return string.format("%.0f", rounded)
    end
    return string.format("%.4g", v)
end

local function ticks(lo: number, hi: number, max_ticks: number?): { number }
    if not is_finite(lo) or not is_finite(hi) then
        return {}
    end
    local count = DEFAULTS.max_ticks
    if max_ticks ~= nil and is_finite(max_ticks) then
        count = math.clamp(math.floor(max_ticks), DEFAULTS.min_ticks, DEFAULTS.max_ticks_cap)
    end
    local reverse = lo > hi
    local a = if reverse then hi else lo
    local b = if reverse then lo else hi
    if is_constant_span(a, b) then
        return { a }
    end

    local span = b - a
    local raw_step = span / math.max(1, count - 1)
    if not is_finite(raw_step) or raw_step <= 0 then
        return if reverse then { b, a } else { a, b }
    end
    local exp = math.floor(math.log10(raw_step))
    local pow10 = 10 ^ exp
    local frac = raw_step / pow10
    local nice_frac = if frac <= 1.5
        then 1
        elseif frac <= 2.25 then 2
        elseif frac <= 3.5 then 2.5
        elseif frac <= 7.0 then 5
        else 10
    local step = nice_frac * pow10
    if not is_finite(step) or step <= 0 then
        return if reverse then { b, a } else { a, b }
    end

    local eps = step * 1e-9
    local lower_lim = a - eps
    if not is_finite(lower_lim) then
        lower_lim = a
    end
    local upper_lim = b + eps
    if not is_finite(upper_lim) then
        upper_lim = b
    end
    local first = math.ceil(lower_lim / step) * step
    local out: { number } = {}
    local guard = 0
    local cur = first
    while is_finite(cur) and cur <= upper_lim and guard < DEFAULTS.max_ticks_cap + 2 do
        local cleaned = if math.abs(cur) < eps then 0.0 else cur
        table.insert(out, cleaned)
        cur += step
        guard += 1
    end
    if #out < 2 then
        out = { a, b }
    end
    if reverse then
        local rev: { number } = {}
        for i = #out, 1, -1 do
            table.insert(rev, out[i])
        end
        return rev
    end
    return out
end

local function draw_badge(bx: number, by: number, max_w: number, text: string, fg: number, border_col: number): number
    local sz = theme.small_size
    local pad_x = theme.space_1
    local avail = max_w - 2 * pad_x
    local shown = fit_text(text, avail, true, sz)
    if shown == "" then
        return 0
    end
    local tw, th = canvas.text_size(shown, { mono = true, size = sz })
    local bw = math.min(max_w, math.ceil(tw + 2 * pad_x))
    local bh = math.ceil(th + 2)
    canvas.rect_filled(bx, by, bw, bh, theme.plate)
    canvas.rect(bx, by, bw, bh, border_col, theme.rule_width)
    canvas.text(bx + pad_x, by + 1, shown, fg, { mono = true, size = sz })
    return bw
end

local function draw_x(x: number, y: number, w: number, lo: number, hi: number, opts: AxisOpts?): ()
    if not is_finite(x) or not is_finite(y) or not is_finite(w) or w <= 1 then
        return
    end
    local line_col = if opts ~= nil and opts.color ~= nil then opts.color else theme.rule
    local text_col = if opts ~= nil and opts.text_color ~= nil then opts.text_color else theme.secondary
    local tick_len = if opts ~= nil and opts.tick_len ~= nil and is_finite(opts.tick_len)
        then math.max(0, opts.tick_len)
        else theme.space_1
    local show_line = if opts ~= nil and opts.show_line ~= nil then opts.show_line else true
    local top_side = opts ~= nil and opts.side == "top"
    local dir = if top_side then -1 else 1
    local sz = theme.small_size
    local _, line_h = canvas.text_size("0", { mono = true, size = sz })
    local lbl_y = if top_side then (y - tick_len - 2 - line_h) else (y + tick_len + 2)

    if show_line then
        canvas.line(x, y, x + w, y, line_col, theme.rule_width)
    end

    if opts ~= nil and opts.empty == true then
        local shown = fit_text("No range", w, false, sz)
        if shown ~= "" then
            local tw, _ = canvas.text_size(shown, { mono = false, size = sz })
            local lx = x + math.max(0, math.floor((w - tw) * 0.5))
            canvas.text(lx, lbl_y, shown, theme.secondary, { mono = false, size = sz })
        end
        return
    end

    if not is_finite(lo) or not is_finite(hi) then
        local badge_w_est = math.min(w, 44)
        local bx = x + math.max(0, math.floor((w - badge_w_est) * 0.5))
        draw_badge(bx, lbl_y, w, "NaN", theme.warning, theme.warning)
        return
    end

    local is_trunc = opts ~= nil and opts.truncated == true
    local right_limit = x + w
    if is_trunc and w >= 88 then
        local tw_b, _ = canvas.text_size("Trunc", { mono = true, size = sz })
        local need_w = math.ceil(tw_b + 2 * theme.space_1)
        if need_w < w * 0.45 then
            local drawn_w = draw_badge(x + w - need_w, lbl_y, need_w, "Trunc", theme.accent, theme.rule)
            if drawn_w > 0 then
                right_limit = x + w - drawn_w - theme.space_1
            end
        end
    end

    local usable_w = math.max(0, right_limit - x)
    if is_constant_span(lo, hi) then
        local cx = x + w * 0.5
        canvas.line(cx, y, cx, y + dir * tick_len, line_col, theme.rule_width)
        local raw_txt = "Const " .. format_tick(lo)
        local tw_raw, _ = canvas.text_size(raw_txt, { mono = true, size = sz })
        local txt = if tw_raw <= usable_w then raw_txt else fit_text(format_tick(lo), usable_w, true, sz)
        if txt ~= "" then
            local tw, _ = canvas.text_size(txt, { mono = true, size = sz })
            local lx = math.clamp(math.floor(cx - tw * 0.5), x, math.max(x, right_limit - tw))
            canvas.text(lx, lbl_y, txt, text_col, { mono = true, size = sz })
        end
    else
        local max_t = if opts ~= nil and opts.max_ticks ~= nil then opts.max_ticks else DEFAULTS.max_ticks
        local vals = ticks(lo, hi, max_t)
        local last_right = x - theme.space_2 - 1
        local min_gap = theme.space_2
        for i = 1, #vals do
            local v = vals[i]
            local u = norm_in_span(v, lo, hi)
            local px = x + u * w
            canvas.line(px, y, px, y + dir * tick_len, line_col, theme.rule_width)
            local txt = fit_text(format_tick(v), usable_w, true, sz)
            if txt ~= "" then
                local tw, _ = canvas.text_size(txt, { mono = true, size = sz })
                local lx = math.clamp(math.floor(px - tw * 0.5), x, math.max(x, right_limit - tw))
                if lx >= last_right + min_gap and lx + tw <= right_limit + 0.5 then
                    canvas.text(lx, lbl_y, txt, text_col, { mono = true, size = sz })
                    last_right = lx + tw
                end
            end
        end
    end

    if opts ~= nil and opts.label ~= nil and opts.label ~= "" then
        local title = fit_text(opts.label, w, false, sz)
        if title ~= "" then
            local tw, th = canvas.text_size(title, { mono = false, size = sz })
            local tx = x + math.max(0, math.floor((w - tw) * 0.5))
            local ty = if top_side then (lbl_y - th - 2) else (lbl_y + line_h + 2)
            canvas.text(tx, ty, title, text_col, { mono = false, size = sz })
        end
    end
end

local function draw_y(x: number, y: number, h: number, lo: number, hi: number, opts: AxisOpts?): ()
    if not is_finite(x) or not is_finite(y) or not is_finite(h) or h <= 1 then
        return
    end
    local line_col = if opts ~= nil and opts.color ~= nil then opts.color else theme.rule
    local text_col = if opts ~= nil and opts.text_color ~= nil then opts.text_color else theme.secondary
    local tick_len = if opts ~= nil and opts.tick_len ~= nil and is_finite(opts.tick_len)
        then math.max(0, opts.tick_len)
        else theme.space_1
    local show_line = if opts ~= nil and opts.show_line ~= nil then opts.show_line else true
    local right_side = opts ~= nil and opts.side == "right"
    local dir = if right_side then 1 else -1
    local sz = theme.small_size

    local default_max_w = if right_side then 64 else math.max(0, x - tick_len - theme.space_2)
    local max_lbl_w = if opts ~= nil and opts.max_label_width ~= nil and is_finite(opts.max_label_width)
        then math.max(0, opts.max_label_width)
        else default_max_w

    if show_line then
        canvas.line(x, y, x, y + h, line_col, theme.rule_width)
    end

    local function draw_side_text(py: number, text: string, mono: boolean, col: number): ()
        local shown = fit_text(text, max_lbl_w, mono, sz)
        if shown == "" then
            return
        end
        local tw, th = canvas.text_size(shown, { mono = mono, size = sz })
        local ty = math.clamp(math.floor(py - th * 0.5), y, math.max(y, y + h - th))
        local tx = if right_side
            then (x + tick_len + theme.space_1)
            else math.max(0, x - tick_len - theme.space_1 - tw)
        canvas.text(tx, ty, shown, col, { mono = mono, size = sz })
    end

    if opts ~= nil and opts.empty == true then
        draw_side_text(y + h * 0.5, "No range", false, theme.secondary)
        return
    end

    if not is_finite(lo) or not is_finite(hi) then
        draw_side_text(y + h * 0.5, "NaN", true, theme.warning)
        return
    end

    if is_constant_span(lo, hi) then
        local cy = y + h * 0.5
        canvas.line(x, cy, x + dir * tick_len, cy, line_col, theme.rule_width)
        draw_side_text(cy, format_tick(lo), true, text_col)
        return
    end

    local max_t = if opts ~= nil and opts.max_ticks ~= nil then opts.max_ticks else DEFAULTS.max_ticks
    local vals = ticks(lo, hi, max_t)
    local _, line_h = canvas.text_size("0", { mono = true, size = sz })
    local min_vgap = line_h + 2
    local placed_ys: { number } = {}

    for i = 1, #vals do
        local v = vals[i]
        local u = norm_in_span(v, lo, hi)
        local py = y + (1.0 - u) * h
        canvas.line(x, py, x + dir * tick_len, py, line_col, theme.rule_width)
        local shown = fit_text(format_tick(v), max_lbl_w, true, sz)
        if shown ~= "" then
            local tw, th = canvas.text_size(shown, { mono = true, size = sz })
            local ty = math.clamp(math.floor(py - th * 0.5), y, math.max(y, y + h - th))
            local collides = false
            for j = 1, #placed_ys do
                if math.abs(ty - placed_ys[j]) < min_vgap then
                    collides = true
                    break
                end
            end
            if not collides then
                local tx = if right_side
                    then (x + tick_len + theme.space_1)
                    else math.max(0, x - tick_len - theme.space_1 - tw)
                canvas.text(tx, ty, shown, text_col, { mono = true, size = sz })
                table.insert(placed_ys, ty)
            end
        end
    end
end

local M: AxisModule = table.freeze({
    DEFAULTS = DEFAULTS,
    ticks = ticks,
    format_tick = format_tick,
    draw_x = draw_x,
    draw_y = draw_y,
})

return M
