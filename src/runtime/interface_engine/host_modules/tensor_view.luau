--!strict
-- Draws tensor grids with color scales and cell inspection.
local DEFAULTS: TensorViewDefaults = table.freeze({
    colormap = "viridis",
    max_side = 48,
    max_cells = 2304,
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
    return DEFAULTS.colormap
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
    local step = 10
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

local function read_dim(raw: any): number
    if type(raw) ~= "number" or not is_finite(raw) then
        return 0
    end
    local d = math.floor(raw)
    if d <= 0 then
        return 0
    end
    return d
end

local function decode_tensor(src: any, opts: TensorViewOpts?): ({ number }, number, number, boolean)
    if type(src) ~= "table" then
        return {}, 0, 0, false
    end
    if src.shape ~= nil and src.values ~= nil and type(src.shape) == "table" and type(src.values) == "table" then
        local shape = src.shape :: { number }
        local vals = src.values :: { number }
        local trunc = src.truncated == true
        local nd = #shape
        local gw = 0
        local gh = 0
        if nd == 2 then
            gh = read_dim(shape[1])
            gw = read_dim(shape[2])
        elseif nd == 3 then
            local d0 = read_dim(shape[1])
            local d1 = read_dim(shape[2])
            local d2 = read_dim(shape[3])
            if d0 > 0 and d1 > 0 and d2 > 0 then
                if d0 == 1 then
                    gh = d1
                    gw = d2
                elseif d2 == 1 then
                    gh = d0
                    gw = d1
                else
                    gh = d1
                    gw = d2
                    trunc = true
                end
            end
        elseif nd == 1 then
            local n0 = read_dim(shape[1])
            if n0 > 0 then
                if opts ~= nil and opts.width ~= nil and opts.height ~= nil then
                    gw = read_dim(opts.width)
                    gh = read_dim(opts.height)
                else
                    gh = 1
                    gw = n0
                end
            end
        end
        if not is_finite(gw) or not is_finite(gh) or gw <= 0 or gh <= 0 or #vals == 0 then
            return {}, 0, 0, trunc
        end
        if gw * gh > #vals then
            trunc = true
        end
        return vals, gw, gh, trunc
    end

    local vals = src :: { number }
    if #vals == 0 then
        return {}, 0, 0, false
    end
    local gw = if opts ~= nil and opts.width ~= nil then read_dim(opts.width) else 0
    local gh = if opts ~= nil and opts.height ~= nil then read_dim(opts.height) else 0
    if gw <= 0 or gh <= 0 then
        local side = math.max(1, math.floor(math.sqrt(#vals)))
        gw = side
        gh = math.max(1, math.floor(#vals / side))
    end
    local trunc = gw * gh > #vals
    return vals, gw, gh, trunc
end

local function make_state(
    hovered: boolean,
    clicked: boolean,
    row: number?,
    col: number?,
    value: number?,
    is_nan_cell: boolean,
    min_v: number?,
    max_v: number?,
    width: number,
    height: number,
    nan_count: number,
    empty: boolean,
    constant: boolean,
    truncated: boolean
): TensorViewState
    return table.freeze({
        hovered = hovered,
        clicked = clicked,
        row = row,
        col = col,
        value = value,
        is_nan_cell = is_nan_cell,
        min = min_v,
        max = max_v,
        width = width,
        height = height,
        nan_count = nan_count,
        empty = empty,
        constant = constant,
        truncated = truncated,
    })
end

local function draw(
    _id: string,
    x: number,
    y: number,
    w: number,
    h: number,
    tensor_or_values: (TensorData | { read [number]: number })?,
    opts: TensorViewOpts?
): TensorViewState
    if not is_finite(x) or not is_finite(y) or not is_finite(w) or not is_finite(h) or w <= 4 or h <= 4 then
        return make_state(false, false, nil, nil, nil, false, nil, nil, 0, 0, 0, true, false, false)
    end

    local pad = theme.space_2
    local sz = theme.small_size
    local _, line_h = canvas.text_size("0", { mono = true, size = sz })
    local badge_h = math.ceil(line_h + 2)
    local cmap = resolve_cmap(if opts ~= nil then opts.colormap else nil)
    local border = if opts ~= nil and opts.border ~= nil then opts.border else true
    local show_caption = if opts ~= nil and opts.show_caption ~= nil then opts.show_caption else true
    local want_cb = (opts == nil or opts.colorbar ~= false) and w >= 150 and h >= 72

    canvas.rect_filled(x, y, w, h, theme.deep)
    canvas.rect(x, y, w, h, theme.rule_faint, theme.rule_width)

    local vals, gw, gh, src_trunc = decode_tensor(tensor_or_values, opts)
    local truncated = src_trunc or (opts ~= nil and opts.truncated == true)
    local has_title = opts ~= nil and opts.title ~= nil and opts.title ~= ""

    local ix = x + pad
    local iy = y + pad
    local iw = math.max(1, w - 2 * pad)
    local ih = math.max(1, h - 2 * pad)

    -- Empty state
    if gw <= 0 or gh <= 0 or #vals == 0 then
        if has_title and opts ~= nil and opts.title ~= nil and ih >= badge_h + 24 then
            local shown = fit_text(opts.title, iw, false, sz)
            if shown ~= "" then
                canvas.text(ix, iy + 1, shown, theme.secondary, { mono = false, size = sz })
            end
            iy += badge_h + 4
            ih = math.max(1, ih - badge_h - 4)
        end
        local cb_w = if want_cb then math.clamp(math.floor(iw * 0.26), 54, 72) else 0
        local img_w = math.max(8, iw - (if want_cb then (cb_w + pad) else 0))
        local img_h = math.max(8, ih - (if show_caption and ih >= line_h + 24 then (line_h + 6) else 0))
        canvas.rect_filled(ix, iy, img_w, img_h, theme.plate)
        draw_hatch(ix, iy, img_w, img_h, theme.rule_faint)
        canvas.rect(ix, iy, img_w, img_h, theme.rule, theme.rule_width)
        local empty_lbl = fit_text("Empty tensor", img_w - 8, false, sz)
        if empty_lbl ~= "" then
            local tw, th = canvas.text_size(empty_lbl, { mono = false, size = sz })
            canvas.text(
                ix + math.max(4, math.floor((img_w - tw) * 0.5)),
                iy + math.max(2, math.floor((img_h - th) * 0.5)),
                empty_lbl,
                theme.secondary,
                { mono = false, size = sz }
            )
        end
        if want_cb then
            colorbar.draw(ix + img_w + pad, iy, cb_w, img_h, cmap, 0, 1, {
                orientation = "vertical",
                empty = true,
            })
        end
        return make_state(false, false, nil, nil, nil, false, nil, nil, 0, 0, 0, true, false, truncated)
    end

    -- Downsample grid dimensions before value loop so even oversized tensors stay fast and within step limits
    local max_cells_cap = if opts ~= nil and opts.max_cells ~= nil and is_finite(opts.max_cells)
        then math.clamp(math.floor(opts.max_cells), 16, 4096)
        else DEFAULTS.max_cells
    local dw = gw
    local dh = gh
    if dw > DEFAULTS.max_side or dh > DEFAULTS.max_side or dw * dh > max_cells_cap then
        truncated = true
        local scale_side = DEFAULTS.max_side / math.max(dw, dh)
        local area = dw * dh
        local scale_cells = if is_finite(area) and area > 0 then math.sqrt(max_cells_cap / area) else scale_side
        local sc = math.min(scale_cells, scale_side)
        dw = math.max(1, math.min(DEFAULTS.max_side, math.floor(gw * sc)))
        dh = math.max(1, math.min(DEFAULTS.max_side, math.floor(gh * sc)))
    end

    local disp_n = dw * dh
    local disp_vals: { number } = table.create(disp_n, 0.0)
    local nan_mask: { boolean } = table.create(disp_n, false)
    local trunc_mask: { boolean } = table.create(disp_n, false)
    local val_count = #vals
    local finite_count = 0
    local nan_count = 0
    local trunc_cell_count = 0
    local data_min = math.huge
    local data_max = -math.huge

    for r = 0, dh - 1 do
        local sr = math.min(gh - 1, math.floor(((r + 0.5) * gh) / dh))
        local src_row_off = sr * gw
        local dst_row_off = r * dw
        for c = 0, dw - 1 do
            local sc = math.min(gw - 1, math.floor(((c + 0.5) * gw) / dw))
            local src_idx = src_row_off + sc + 1
            local dst_idx = dst_row_off + c + 1
            if src_idx > val_count then
                trunc_cell_count += 1
                trunc_mask[dst_idx] = true
                disp_vals[dst_idx] = 0.0
            else
                local raw_v = vals[src_idx]
                if type(raw_v) == "number" and is_finite(raw_v) then
                    finite_count += 1
                    disp_vals[dst_idx] = raw_v
                    if raw_v < data_min then
                        data_min = raw_v
                    end
                    if raw_v > data_max then
                        data_max = raw_v
                    end
                else
                    nan_count += 1
                    nan_mask[dst_idx] = true
                    disp_vals[dst_idx] = 0.0
                end
            end
        end
    end

    local has_nan = nan_count > 0
    local has_trunc_cells = trunc_cell_count > 0
    local all_nan = finite_count == 0 and nan_count > 0
    local all_missing = finite_count == 0 and nan_count == 0
    local lo: number = if opts ~= nil and opts.min ~= nil and is_finite(opts.min)
        then opts.min
        elseif finite_count > 0 then data_min
        else 0.0
    local hi: number = if opts ~= nil and opts.max ~= nil and is_finite(opts.max)
        then opts.max
        elseif finite_count > 0 then data_max
        else 1.0
    if lo > hi then
        lo, hi = hi, lo
    end
    local is_const = (finite_count > 0) and is_constant_span(lo, hi)

    -- Header row (title on left, NaN / Truncated badges on right)
    local need_header = has_title or has_nan or truncated
    if need_header and ih >= badge_h + 24 then
        local right_x = ix + iw
        if truncated then
            local dw_b = draw_badge_right(right_x, iy, math.max(0, right_x - ix), "Truncated", theme.accent, theme.rule)
            if dw_b > 0 then
                right_x -= (dw_b + theme.space_1)
            end
        end
        if has_nan then
            local dw_n = draw_badge_right(right_x, iy, math.max(0, right_x - ix), "NaN", theme.warning, theme.warning)
            if dw_n > 0 then
                right_x -= (dw_n + theme.space_1)
            end
        end
        if has_title and opts ~= nil and opts.title ~= nil then
            local shown = fit_text(opts.title, math.max(0, right_x - ix), false, sz)
            if shown ~= "" then
                canvas.text(ix, iy + 1, shown, theme.secondary, { mono = false, size = sz })
            end
        end
        iy += badge_h + 4
        ih = math.max(1, ih - badge_h - 4)
    end

    -- Reserve bottom caption row
    local caption_h = if show_caption and ih >= line_h + 20 then (line_h + 4) else 0
    local body_h = math.max(8, ih - caption_h)
    local cb_w = if want_cb then math.clamp(math.floor(iw * 0.25), 54, 72) else 0
    local img_area_w = math.max(8, iw - (if want_cb then (cb_w + pad) else 0))

    -- Aspect-preserving fit inside (img_area_w, body_h)
    local aspect = gw / gh
    local draw_w = img_area_w
    local draw_h = body_h
    if img_area_w / body_h > aspect then
        draw_h = body_h
        draw_w = math.max(4, math.floor(draw_h * aspect))
    else
        draw_w = img_area_w
        draw_h = math.max(4, math.floor(draw_w / aspect))
    end
    local dx = math.floor(ix + (img_area_w - draw_w) * 0.5)
    local dy = math.floor(iy + (body_h - draw_h) * 0.5)

    -- Render tensor image + NaN / truncated cell masks
    if all_nan then
        canvas.rect_filled(dx, dy, draw_w, draw_h, theme.plate)
        draw_hatch(dx, dy, draw_w, draw_h, theme.rule)
        canvas.rect(dx, dy, draw_w, draw_h, theme.warning, theme.rule_width)
    elseif all_missing then
        canvas.rect_filled(dx, dy, draw_w, draw_h, theme.deep)
        draw_hatch(dx, dy, draw_w, draw_h, theme.rule_faint)
        canvas.rect(dx, dy, draw_w, draw_h, theme.rule, theme.rule_width)
    else
        local img_min = lo
        local img_max = hi
        if is_const then
            for i = 1, disp_n do
                disp_vals[i] = 0.5
            end
            img_min = 0.0
            img_max = 1.0
        elseif not is_finite(hi - lo) then
            for i = 1, disp_n do
                disp_vals[i] = norm_in_span(disp_vals[i], lo, hi)
            end
            img_min = 0.0
            img_max = 1.0
        end
        canvas.image(dx, dy, draw_w, draw_h, disp_vals, dw, dh, {
            colormap = cmap,
            min = img_min,
            max = img_max,
            border = border,
        })
        if has_nan or has_trunc_cells then
            local cw = draw_w / dw
            local ch = draw_h / dh
            if has_trunc_cells then
                local trunc_rects = 0
                for r = 0, dh - 1 do
                    local y0 = math.floor(dy + r * ch)
                    local y1 = math.max(y0 + 1, math.floor(dy + (r + 1) * ch))
                    local c = 0
                    while c < dw do
                        if trunc_mask[r * dw + c + 1] then
                            local c_end = c + 1
                            while c_end < dw and trunc_mask[r * dw + c_end + 1] do
                                c_end += 1
                            end
                            local x0 = math.floor(dx + c * cw)
                            local x1 = math.max(x0 + 1, math.floor(dx + c_end * cw))
                            canvas.rect_filled(x0, y0, x1 - x0, y1 - y0, theme.deep)
                            if (x1 - x0) >= 3 and (y1 - y0) >= 3 and trunc_rects < 192 then
                                canvas.rect(x0, y0, x1 - x0, y1 - y0, theme.rule_faint, theme.rule_width)
                            end
                            trunc_rects += 1
                            c = c_end
                        else
                            c += 1
                        end
                    end
                end
            end
            if has_nan then
                local mask_rects = 0
                for r = 0, dh - 1 do
                    local y0 = math.floor(dy + r * ch)
                    local y1 = math.max(y0 + 1, math.floor(dy + (r + 1) * ch))
                    local c = 0
                    while c < dw do
                        if nan_mask[r * dw + c + 1] then
                            local c_end = c + 1
                            while c_end < dw and nan_mask[r * dw + c_end + 1] do
                                c_end += 1
                            end
                            local x0 = math.floor(dx + c * cw)
                            local x1 = math.max(x0 + 1, math.floor(dx + c_end * cw))
                            canvas.rect_filled(x0, y0, x1 - x0, y1 - y0, theme.plate)
                            if (x1 - x0) >= 3 and (y1 - y0) >= 3 and mask_rects < 192 then
                                canvas.line(x0, y0, x1, y1, theme.warning, theme.rule_width)
                                canvas.rect(x0, y0, x1 - x0, y1 - y0, theme.warning, theme.rule_width)
                            end
                            mask_rects += 1
                            c = c_end
                        else
                            c += 1
                        end
                    end
                end
            end
        end
    end

    -- Integrated vertical colorbar
    if want_cb then
        local cb_lo = if all_nan then (0 / 0) else lo
        local cb_hi = if all_nan then (0 / 0) else hi
        colorbar.draw(ix + img_area_w + pad, dy, cb_w, draw_h, cmap, cb_lo, cb_hi, {
            orientation = "vertical",
            empty = all_missing,
            has_nan = has_nan,
            truncated = truncated,
        })
    end

    -- Cell hover hit-test and highlight
    local lp = canvas.local_pointer()
    local hovered = lp.hovered and lp.x >= dx and lp.x < dx + draw_w and lp.y >= dy and lp.y < dy + draw_h
    local clicked = hovered and lp.clicked
    local h_row: number? = nil
    local h_col: number? = nil
    local h_val: number? = nil
    local h_is_nan = false
    local h_is_trunc = false

    if hovered then
        local c = math.clamp(math.floor(((lp.x - dx) / draw_w) * gw), 0, gw - 1)
        local r = math.clamp(math.floor(((lp.y - dy) / draw_h) * gh), 0, gh - 1)
        h_row = r
        h_col = c
        local src_idx = r * gw + c + 1
        if src_idx > val_count then
            h_is_trunc = true
        else
            local raw_v = vals[src_idx]
            if type(raw_v) == "number" and is_finite(raw_v) then
                h_val = raw_v
            else
                h_is_nan = true
            end
        end
        local cell_x0 = math.floor(dx + (c * draw_w) / gw)
        local cell_y0 = math.floor(dy + (r * draw_h) / gh)
        local cell_w = math.max(2, math.floor(dx + ((c + 1) * draw_w) / gw) - cell_x0)
        local cell_h = math.max(2, math.floor(dy + ((r + 1) * draw_h) / gh) - cell_y0)
        canvas.rect(cell_x0, cell_y0, cell_w, cell_h, theme.line, 1.5)
    end

    -- Footer caption
    if caption_h > 0 then
        local cap_y = iy + body_h + 4
        local cap_txt: string
        local cap_col = theme.secondary
        if hovered and h_row ~= nil and h_col ~= nil then
            if h_is_trunc then
                cap_txt = string.format("[%d,%d] = (truncated)", h_row, h_col)
                cap_col = theme.secondary
            else
                local v_str = if h_val ~= nil then axis.format_tick(h_val) else "NaN"
                cap_txt = string.format("[%d,%d] = %s", h_row, h_col, v_str)
                cap_col = if h_is_nan then theme.warning else theme.text
            end
        elseif all_nan then
            cap_txt = string.format("%dx%d  All NaN", gh, gw)
            cap_col = theme.warning
        elseif all_missing then
            cap_txt = string.format("%dx%d  Truncated", gh, gw)
            cap_col = theme.secondary
        elseif is_const then
            cap_txt = "Constant " .. axis.format_tick(lo)
            cap_col = theme.secondary
        elseif has_nan then
            cap_txt = string.format("%dx%d  [%s, %s]  %d NaN", gh, gw, axis.format_tick(lo), axis.format_tick(hi), nan_count)
        else
            cap_txt = string.format("%dx%d  [%s, %s]", gh, gw, axis.format_tick(lo), axis.format_tick(hi))
        end
        local shown = fit_text(cap_txt, iw, true, sz)
        if shown ~= "" then
            canvas.text(ix, cap_y, shown, cap_col, { mono = true, size = sz })
        end
    end

    return make_state(
        hovered,
        clicked,
        h_row,
        h_col,
        h_val,
        h_is_nan,
        if all_nan or all_missing then nil else lo,
        if all_nan or all_missing then nil else hi,
        gw,
        gh,
        nan_count,
        false,
        is_const,
        truncated
    )
end

local M: TensorViewModule = table.freeze({
    DEFAULTS = DEFAULTS,
    draw = draw,
})

return M
