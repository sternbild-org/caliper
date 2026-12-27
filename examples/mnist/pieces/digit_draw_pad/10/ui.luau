--!strict

local MNIST_MEAN = 0.1307
local MNIST_STD = 0.3081

local CELLS = 784
local normalized: buffer = buffer.create(CELLS * 4)

-- An open stroke with its last point in cells. The app window has the empty name, and each browser page has its ID.
type Stroke = { window: string, gesture: number, x: number, y: number }

-- What a person did in one window: points of a gesture, its end, or a press of Clear, Center or a stamp.
type Input = {
    serial: number?,
    window: string,
    gesture: number,
    action: string,
    begins: boolean?,
    erase: boolean?,
    radius: number?,
    digit: number?,
    points: { number }?, -- x and y in turn
}

type StrokeProps = {
    epoch: number,
    revision: number,
    gesture: number,
    pixels: { number },
    retained_input: { number }?,
    request_full: boolean,
    connected: boolean,
    square: number,
    updating: boolean,
    missing: boolean,
    -- The input of the browser pages. In the app window the pad paints it into the ink. In a page, `remote` is true,
    -- the ink belongs to the app window, and the input is what this page sent and the ink does not have yet.
    serial: number,
    rasters: { { number } },
    strokes: { Stroke },
    input: { Input },
    remote: boolean?,
    writable: boolean?,
    window: string?,
    last_gesture: number?,
}

-- The edit that the host did not take yet. The pad sends it again in each draw.
type Edit = {
    revision: number,
    input: { Input },
    raw: buffer?,
    changed: boolean,
    replaced: boolean,
    follows: boolean,
    has_input: boolean,
    stamp: number?,
}

-- The cells are float32 numbers, as in the host, thus each window paints the same ink from the same points. The first
-- raster is the ink. While strokes are open, raster i + 1 is the ink without each stroke k whose bit k - 1 is in i.
-- Each input changes all of them, thus a cancel removes one stroke and keeps what came after it.
local rasters: { buffer } = { buffer.create(CELLS * 4) }
local strokes: { Stroke } = {}
local painted = 0

local tool_mode = 1
local brush_radius = 1.95
local pending: Edit? = nil
local run: string? = nil
local gesture_number = 0
local epoch: number? = nil
local dragging = false
-- A point is a place in the pad. Thus the pad keeps its size and its place while a stroke is open, also when a review
-- card makes the panel smaller. After the stroke it takes the size of the panel.
local pad_size = 0
local pad_x_offset = 0
local READ_ONLY = "Read-only view: model evaluation is unavailable."
local NO_RESULT = "No result at this step"
-- These texts appear with the first ink. A new glyph holds a frame until its upload, thus the empty pad
-- measures each text in its font, and that ink appears in its own frame.
local WAIT_RUN = "Waiting for a run"
local WAIT_RESULT = "Waiting for a result"
local WAIT_PROBABILITIES = "Waiting for probabilities"

local function canvas_is_empty(): boolean
    for i = 0, CELLS - 1 do
        if buffer.readf32(rasters[1], i * 4) > 0.0 then return false end
    end
    return true
end

local function center_offset(raster: buffer): (number, number)
    local sum_w = 0.0
    local sum_x = 0.0
    local sum_y = 0.0
    for y = 0, 27 do
        for x = 0, 27 do
            local v = buffer.readf32(raster, (y * 28 + x) * 4)
            if v > 0.01 then
                sum_w += v
                sum_x += v * x
                sum_y += v * y
            end
        end
    end
    if sum_w < 1e-3 then
        return 0, 0
    end
    local dx = math.floor(13.5 - (sum_x / sum_w) + 0.5)
    local dy = math.floor(13.5 - (sum_y / sum_w) + 0.5)
    return dx, dy
end

-- Whether the last input centered the ink. The model then gets the ink as the pad shows it, because Center can move a
-- part of the drawing off the pad, and the center of the rest is at another place.
local is_centered = false

-- Gives each cell of the centered ink to `write`.
local function centered(raster: buffer, write: (number, number) -> ()): ()
    local dx, dy = center_offset(raster)
    for y = 0, 27 do
        for x = 0, 27 do
            local sx, sy = x - dx, y - dy
            local inside = sx >= 0 and sx < 28 and sy >= 0 and sy < 28
            write((y * 28 + x) * 4, if inside then buffer.readf32(raster, (sy * 28 + sx) * 4) else 0)
        end
    end
end

-- The input of the model. False for an empty pad.
local function normalize_ink(): boolean
    if canvas_is_empty() then return false end
    local function write(offset: number, v: number): ()
        buffer.writef32(normalized, offset, (v - MNIST_MEAN) / MNIST_STD)
    end
    if not is_centered then
        centered(rasters[1], write)
    else
        for offset = 0, (CELLS - 1) * 4, 4 do write(offset, buffer.readf32(rasters[1], offset)) end
    end
    return true
end

local function center_ink(raster: buffer): ()
    local moved = buffer.create(CELLS * 4)
    centered(raster, function(offset, v) buffer.writef32(moved, offset, v) end)
    buffer.copy(raster, 0, moved)
end

local function copy_of(raster: buffer): buffer
    local copy = buffer.create(CELLS * 4)
    buffer.copy(copy, 0, raster)
    return copy
end

local function from_values(values: { number }): buffer
    local raster = buffer.create(CELLS * 4)
    for i = 1, CELLS do buffer.writef32(raster, (i - 1) * 4, values[i]) end
    return raster
end

local function paint_dab(raster: buffer, gx: number, gy: number, radius: number, erase: boolean): boolean
    local changed = false
    local r2 = radius * radius
    local inv_r2 = 1.0 / r2
    local r_ceil = math.ceil(radius + 0.5)
    local x0 = math.max(0, math.floor(gx - r_ceil))
    local x1 = math.min(27, math.ceil(gx + r_ceil))
    local y0 = math.max(0, math.floor(gy - r_ceil))
    local y1 = math.min(27, math.ceil(gy + r_ceil))
    for py = y0, y1 do
        local dy = (py + 0.5) - gy
        local row_off = py * 28
        for px = x0, x1 do
            local dx = (px + 0.5) - gx
            local d2 = dx * dx + dy * dy
            if d2 < r2 then
                local t = 1.0 - d2 * inv_r2
                local falloff = t * t * (3.0 - 2.0 * t)
                local offset = (row_off + px) * 4
                local cur = buffer.readf32(raster, offset)
                local nxt = cur
                if erase then
                    nxt = math.max(0.0, cur - falloff * 0.92)
                else
                    local strength = math.min(1.0, falloff * 1.18)
                    if strength > cur then
                        nxt = strength
                    end
                end
                if math.abs(nxt - cur) > 1e-4 then
                    buffer.writef32(raster, offset, nxt)
                    changed = true
                end
            end
        end
    end
    return changed
end

local function paint_segment(raster: buffer, x0: number, y0: number, x1: number, y1: number, radius: number, erase: boolean): boolean
    local dx = x1 - x0
    local dy = y1 - y0
    local dist = math.sqrt(dx * dx + dy * dy)
    local steps = math.max(1, math.ceil(dist / 0.35))
    local changed = false
    for s = 0, steps do
        local f = s / steps
        if paint_dab(raster, x0 + dx * f, y0 + dy * f, radius, erase) then
            changed = true
        end
    end
    return changed
end

local function stroke_polyline(raster: buffer, pts: { { number } }, radius: number): ()
    for i = 1, #pts - 1 do
        local a = pts[i]
        local b = pts[i + 1]
        paint_segment(raster, a[1], a[2], b[1], b[2], radius, false)
    end
end

local function stroke_arc(raster: buffer, cx: number, cy: number, rx: number, ry: number, a0: number, a1: number, segs: number, radius: number): ()
    local prev_x = cx + math.cos(a0) * rx
    local prev_y = cy + math.sin(a0) * ry
    for i = 1, segs do
        local a = a0 + (a1 - a0) * (i / segs)
        local nx = cx + math.cos(a) * rx
        local ny = cy + math.sin(a) * ry
        paint_segment(raster, prev_x, prev_y, nx, ny, radius, false)
        prev_x = nx
        prev_y = ny
    end
end

local function stamp_digit_strokes(raster: buffer, digit: number): ()
    buffer.fill(raster, 0, 0)
    local r = 2.05
    if digit == 0 then
        stroke_arc(raster, 14.0, 14.0, 5.8, 8.2, 0.0, math.pi * 2.0, 28, r)
    elseif digit == 1 then
        stroke_polyline(raster, { { 11.5, 7.5 }, { 14.5, 5.0 }, { 14.0, 23.0 } }, r)
    elseif digit == 2 then
        stroke_arc(raster, 14.0, 9.5, 5.5, 4.5, math.pi * 1.12, math.pi * 2.08, 16, r)
        stroke_polyline(raster, { { 19.3, 10.5 }, { 15.0, 16.5 }, { 8.5, 22.5 }, { 20.5, 22.5 } }, r)
    elseif digit == 3 then
        stroke_arc(raster, 13.5, 9.2, 5.2, 4.2, -math.pi * 0.85, math.pi * 0.52, 16, r)
        stroke_arc(raster, 13.5, 18.2, 5.6, 4.8, -math.pi * 0.52, math.pi * 0.85, 16, r)
    elseif digit == 4 then
        stroke_polyline(raster, { { 17.0, 5.5 }, { 8.5, 16.0 }, { 20.5, 16.0 } }, r)
        stroke_polyline(raster, { { 17.0, 5.5 }, { 17.0, 23.0 } }, r)
    elseif digit == 5 then
        stroke_polyline(raster, { { 19.5, 5.5 }, { 10.5, 5.5 }, { 9.5, 13.0 }, { 14.0, 12.2 } }, r)
        stroke_arc(raster, 13.8, 17.5, 5.8, 5.2, -math.pi * 0.45, math.pi * 0.85, 18, r)
    elseif digit == 6 then
        stroke_arc(raster, 14.8, 13.5, 6.2, 8.2, -math.pi * 0.35, -math.pi * 1.15, 14, r)
        stroke_arc(raster, 13.8, 17.8, 5.2, 4.9, 0.0, math.pi * 2.0, 22, r)
    elseif digit == 7 then
        stroke_polyline(raster, { { 8.0, 6.0 }, { 20.5, 6.0 }, { 12.5, 23.0 } }, r)
    elseif digit == 8 then
        stroke_arc(raster, 14.0, 9.5, 4.8, 4.2, 0.0, math.pi * 2.0, 20, r)
        stroke_arc(raster, 14.0, 18.2, 5.6, 4.9, 0.0, math.pi * 2.0, 22, r)
    elseif digit == 9 then
        stroke_arc(raster, 13.8, 10.0, 5.2, 4.6, 0.0, math.pi * 2.0, 22, r)
        stroke_polyline(raster, { { 19.0, 10.2 }, { 16.5, 23.0 } }, r)
    end
end

local function find_stroke(window: string): number?
    for k, stroke in strokes do
        if stroke.window == window then return k end
    end
    return nil
end

local function open_stroke(window: string, gesture: number, x: number, y: number): number
    for i = 1, #rasters do table.insert(rasters, copy_of(rasters[i])) end
    table.insert(strokes, { window = window, gesture = gesture, x = x, y = y })
    return #strokes
end

local function close_stroke(k: number, cancel: boolean): ()
    local bit = bit32.lshift(1, k - 1)
    local kept: { buffer } = {}
    for i = 0, #rasters - 1 do
        if not bit32.btest(i, bit) then table.insert(kept, rasters[(if cancel then i + bit else i) + 1]) end
    end
    rasters = kept
    table.remove(strokes, k)
end

-- Paints one input. The first result is true when the ink changed, and the second one when the input replaced the
-- drawing, thus an evaluation of the ink before it is of no use. The third one is false for a gesture that is closed.
local function apply(input: Input): (boolean, boolean, boolean)
    local k = find_stroke(input.window)
    if k and strokes[k].gesture ~= input.gesture then
        close_stroke(k, false) -- its release did not arrive
        k = nil
    end
    if input.action == "ink" then
        local points = input.points or {}
        local radius, erase = input.radius or 0, input.erase == true
        local changed = false
        for p = 1, #points - 1, 2 do
            local x, y = points[p], points[p + 1]
            local from: Stroke? = if k then strokes[k] else nil
            if not k then
                -- The app window closed this gesture, for example because the cursor moved.
                if not input.begins then return false, false, false end
                k = open_stroke(input.window, input.gesture, x, y)
            end
            local bit = bit32.lshift(1, (k :: number) - 1)
            for i = 0, #rasters - 1 do
                if not bit32.btest(i, bit) then
                    local raster = rasters[i + 1]
                    local painted_here = if from then paint_segment(raster, from.x, from.y, x, y, radius, erase)
                        else paint_dab(raster, x, y, radius, erase)
                    if i == 0 and painted_here then changed = true end
                end
            end
            local stroke = strokes[k :: number]
            stroke.x, stroke.y = x, y
        end
        if changed then is_centered = false end
        return changed, false, true
    elseif input.action == "release" or input.action == "cancel" then
        if not k then return false, false, false end
        local cancel = input.action == "cancel"
        close_stroke(k, cancel)
        if cancel then is_centered = false end
        return cancel, cancel, true
    end
    for _, raster in rasters do
        if input.action == "clear" then
            buffer.fill(raster, 0, 0)
        else
            if input.action == "stamp" then stamp_digit_strokes(raster, input.digit or 0) end
            center_ink(raster)
        end
    end
    is_centered = input.action ~= "clear"
    return true, true, true
end

-- Takes the ink of the host in place of the own copy.
local function load_ink(pen: StrokeProps): ()
    rasters = { from_values(pen.pixels) }
    for _, values in pen.rasters do table.insert(rasters, from_values(values)) end
    strokes = {}
    for _, stroke in pen.strokes do
        if #rasters < bit32.lshift(1, #strokes + 1) then
            -- A page does not get the ink without its stroke. The app window sends it after a cancel.
            for i = 1, #rasters do table.insert(rasters, copy_of(rasters[i])) end
        end
        table.insert(strokes, { window = stroke.window, gesture = stroke.gesture, x = stroke.x, y = stroke.y })
    end
    painted = pen.serial
    is_centered = false
end

-- A point in 1/100 of a cell. The command carries it, thus the app window and the page paint the same numbers.
local function rounded(v: number): number
    return math.floor(v * 100 + 0.5) / 100
end

-- The classification row contains the model step, the normalized input, and ten scores.
local function result_scores(result: TensorData?): { number }?
    if not result or result.truncated or #result.shape ~= 2 or result.shape[1] ~= 1
        or result.shape[2] ~= 795 or #result.values ~= 795 then return nil end
    local scores: { number } = table.create(10, 0)
    for c = 1, 10 do
        local prob = result.values[785 + c]
        if prob ~= prob or prob < 0 or prob > 1 then return nil end
        scores[c] = prob
    end
    return scores
end

return {
    draw = function(ctx: UiContext): ()
        local pen: StrokeProps? = ctx.props and ctx.props.stroke
        local can_eval = ctx.can_evaluate and pen ~= nil
        local remote = pen ~= nil and pen.remote == true
        local can_draw = can_eval or (remote and pen ~= nil and pen.writable == true)
        local read_only = not can_eval and not ctx.app_evaluates
        local held = not cursor.get().live
        local window = if pen and pen.window then pen.window else ""
        if pen then
            if ctx.run ~= run or epoch ~= pen.epoch then
                pending = nil
                dragging = (remote or not held) and pen.gesture > 0
                gesture_number = if ctx.run ~= run then pen.gesture else math.max(gesture_number, pen.gesture)
                gesture_number = math.max(gesture_number, pen.last_gesture or 0)
                run, epoch = ctx.run, pen.epoch
            end
            if pending and pending.revision <= pen.revision then pending = nil end
            if not pending then load_ink(pen) end
        end
        local result = sources.tensor("eval_result")
        local probs = if sources.evaluation_id("eval_result") then result_scores(result) else nil
        local own: { Input } = {}
        local edited = false
        local ink_changed = false
        local replaced = false
        local follows = false

        local function paint(input: Input): ()
            local changed, replaces, open = apply(input)
            edited = true
            ink_changed = ink_changed or changed
            replaced = replaced or replaces
            follows = follows or open
        end

        -- A page paints its input again from the host until the ink has it.
        local function paint_input(): ()
            if not pen then return end
            for _, input in pen.input do
                local serial = input.serial or 0
                if serial > painted then
                    paint(input)
                    painted = serial
                end
            end
        end

        if remote then
            paint_input()
            edited, ink_changed, replaced, follows = false, false, false, false
        end

        local function act(input: Input): ()
            paint(input)
            table.insert(own, input)
        end

        local function press(action: string, digit: number?): ()
            gesture_number += 1
            dragging = false
            act({ window = window, gesture = gesture_number, action = action, digit = digit })
        end

        -- The host takes the stamp and its reset together. Until then the state keeps the digit, and one stamp is enough.
        local stamp = state_typed.int("stamp_digit", -1, -1, 9)
        local new_stamp: number? = nil
        if stamp >= 0 and can_eval and not (pending and pending.stamp == stamp) then
            press("stamp", stamp)
            new_stamp = stamp
        end

        local avail_w, avail_h = ui.avail_size()
        local w = math.max(120, math.floor(avail_w))
        local h = math.max(240, math.floor(avail_h))
        local banner_h = 46
        if not dragging or pad_size == 0 then
            pad_size = math.clamp(math.min(w, h - banner_h - 250), 140, 326)
            pad_x_offset = math.max(0, math.floor((w - pad_size) * 0.5))
        end

        -- Reserve the original layout. Process the controls and ink before painting the result.
        local banner_x, banner_y = ui.cursor_pos()
        ui.dummy(w, banner_h)
        if read_only and probs then ui.text_muted(READ_ONLY) end
        ui.spacing()
        local pad_x, pad_y = ui.cursor_pos()
        ui.dummy(pad_size, pad_size)
        ui.spacing()
        ui.disabled(not can_draw, function()
            local next_mode, mode_changed = ui.segmented("##tool", tool_mode, { "Draw", "Erase" })
            if mode_changed then
                tool_mode = next_mode
            end
            ui.same_line()
            if ui.button("Clear") and can_draw then press("clear") end
            ui.same_line()
            if ui.button("Center") and can_draw then press("center") end

            local next_brush, brush_changed = ui.slider("Brush", brush_radius, 1.1, 3.2, { format = "%.2f px" })
            if brush_changed then
                brush_radius = next_brush
            end
        end)

        ui.text_muted("Stamps")
        local single_row = (w >= 290)
        if single_row then
            ui.same_line()
        end
        ui.disabled(not can_draw, function()
            for d = 0, 9 do
                if not single_row and d == 5 then
                    -- start second row cleanly aligned at left margin
                elseif d > 0 then
                    ui.same_line(0, theme.space_1)
                end
                if ui.small_button(string.format("%d", d)) and can_draw then press("stamp", d) end
            end
        end)

        local bars_x, bars_y = ui.cursor_pos()
        ui.set_cursor_pos(pad_x + pad_x_offset, pad_y)
        canvas.begin("digit_pad", pad_size, pad_size)
        local lp = canvas.local_pointer()
        local x, y, stroke = canvas.drag("ink", lp.x, lp.y, {
            radius = 0, min_x = 0, min_y = 0, max_x = pad_size, max_y = pad_size,
        })
        local ex, ey, erase = canvas.drag("eraser", lp.x, lp.y, {
            button = "right", radius = 0, min_x = 0, min_y = 0, max_x = pad_size, max_y = pad_size,
        })
        local gesture = if erase.active or erase.released or erase.cancelled then erase else stroke
        local erase_now = erase.active or erase.released or tool_mode == 2
        if erase.active or erase.released then x, y = ex, ey end
        local cell_scale = 28 / pad_size
        if can_draw and #own == 0 and gesture.started then
            gesture_number += 1
            dragging = true
        end
        local use_gesture = can_draw and dragging and #own == 0
        local is_stroke = use_gesture and (gesture.active or gesture.released)
        if use_gesture and gesture.cancelled then
            act({ window = window, gesture = gesture_number, action = "cancel" })
        elseif is_stroke then
            local px, py = rounded(x * cell_scale), rounded(y * cell_scale)
            local k = find_stroke(window)
            local last: Stroke? = if k then strokes[k] else nil
            if not last or last.gesture ~= gesture_number or last.x ~= px or last.y ~= py then
                act({ window = window, gesture = gesture_number, action = "ink", begins = gesture.started,
                    erase = erase_now, radius = brush_radius, points = { px, py } })
            end
            if gesture.released then
                act({ window = window, gesture = gesture_number, action = "release" })
            end
        end
        if not gesture.active then dragging = false end
        if can_eval then paint_input() end

        if pen and can_draw then
            if edited then
                local before = pending
                local changed = ink_changed or (before ~= nil and before.changed)
                local input = if before then before.input else {}
                table.move(own, 1, #own, #input + 1, input)
                local raw: buffer? = nil
                if can_eval then
                    local joined = buffer.create(#rasters * CELLS * 4)
                    for i, raster in rasters do buffer.copy(joined, (i - 1) * CELLS * 4, raster) end
                    raw = joined
                end
                pending = {
                    revision = pen.revision + 1,
                    input = input,
                    raw = raw,
                    changed = changed,
                    replaced = replaced or (before ~= nil and before.replaced),
                    follows = follows or (before ~= nil and before.follows),
                    has_input = can_eval and changed and normalize_ink(),
                    stamp = new_stamp or (if before then before.stamp else nil),
                }
            end
            if pending and remote then
                cmd.run("stroke.edit", { revision = pending.revision, epoch = pen.epoch, input = pending.input })
            elseif pending then
                cmd.run("stroke.edit", { revision = pending.revision, replaced = pending.replaced, serial = painted,
                    strokes = strokes, raw = pending.raw })
                if pending.stamp then state.set("stamp_digit", -1) end
                -- New ink shows with its result at the live step. Late points of a closed gesture leave the cursor.
                if held and pending.follows then cursor.follow() end
            end
            local has_input = pending ~= nil and pending.has_input
            if not held and not pending and pen.request_full then
                if pen.retained_input then
                    normalized = from_values(pen.retained_input)
                    has_input = true
                else
                    has_input = normalize_ink()
                end
            end
            if not held and has_input then
                cmd.run("run.eval", {
                    shape = { 1, 1, 28, 28 },
                    values = normalized,
                    reply = "full",
                    tag = 1,
                    expand = { occlude = { size = pen.square, stride = 1, fill = 0 } },
                })
            end
        end

        local cell_px = pad_size / 28.0
        local live_ink = pen ~= nil and (can_eval or remote) and (not held or pending ~= nil or (remote and #pen.input > 0))
        canvas.rect_filled(0, 0, pad_size, pad_size, theme.colormap("greys", 0.0))
        for i = 1, 784 do
            local v = if live_ink then buffer.readf32(rasters[1], (i - 1) * 4)
                elseif result and probs then math.clamp(result.values[i + 1] * MNIST_STD + MNIST_MEAN, 0.0, 1.0)
                else 0.0
            if v > 0.0 then
                local px = ((i - 1) % 28) * cell_px
                local py = math.floor((i - 1) / 28) * cell_px
                canvas.rect_filled(px, py, cell_px, cell_px, theme.colormap("greys", v))
            end
        end

        local grid_col = theme.with_alpha(theme.rule, 46)
        for g = 4, 24, 4 do
            local pos = g * cell_px
            canvas.line(pos, 0, pos, pad_size, grid_col, 1.0)
            canvas.line(0, pos, pad_size, pos, grid_col, 1.0)
        end
        local mid = pad_size * 0.5
        local mid_col = theme.with_alpha(theme.secondary, 65)
        canvas.line(mid - 6, mid, mid + 6, mid, mid_col, 1.0)
        canvas.line(mid, mid - 6, mid, mid + 6, mid_col, 1.0)

        if lp.hovered and (can_draw or not ctx.app_evaluates) or is_stroke then
            local br_px = brush_radius * cell_px
            local ring_col = if erase_now then theme.warning else theme.accent
            canvas.circle(lp.x, lp.y, br_px, theme.with_alpha(ring_col, 220), 1.4)
        end

        local border_col = if is_stroke then theme.accent else theme.rule
        canvas.rect(0, 0, pad_size, pad_size, border_col, if is_stroke then 1.5 else 1.0)
        canvas.finish()

        local updating = probs ~= nil and pen and pen.updating == true
        local missing = pen and pen.missing
        local has_ink = pen ~= nil and not canvas_is_empty()
        local connected = pen ~= nil and pen.connected
        local top_digit = -1
        local top_prob = 0.0
        local second_prob = 0.0
        if probs then
            for d = 0, 9 do
                local p = probs[d + 1]
                if p > top_prob then
                    second_prob = top_prob
                    top_prob = p
                    top_digit = d
                elseif p > second_prob then
                    second_prob = p
                end
            end
        end

        ui.set_cursor_pos(banner_x, banner_y)
        canvas.begin("pred_banner", w, banner_h)
        canvas.rect_filled(0, 0, w, banner_h, theme.plate)
        canvas.rect(0, 0, w, banner_h, theme.rule, 1.0)
        if probs and top_digit >= 0 then
            canvas.circle_filled(12, 23, 4.0, theme.status_run)
            -- The digit and the percentage are the result, thus they get their width first. They become smaller only when
            -- the card has no room for them alone.
            local digit_text = string.format("%d", top_digit)
            local pct_text = string.format("%5.1f%%", top_prob * 100.0)
            local digit_w = canvas.text_size(digit_text, { mono = true, size = 28 })
            local pct_w = canvas.text_size(pct_text, { mono = true, size = 18 })
            local result_w = digit_w + 8 + pct_w
            local scale = math.min(1.0, (w - 24 - 10) / result_w)
            local digit_size = math.max(theme.small_size, math.floor(28 * scale))
            local pct_size = math.max(theme.small_size, math.floor(18 * scale))
            local pct_right = w - 10
            -- The words on the left show when the rest of the card has room for them. The state of the result says more
            -- than its label, thus it stays longer.
            local left_room = w - 24 - 8 - result_w - 10
            local status = if missing then "Previous" elseif updating then "Updating" else nil
            for _, words in { if status then "PREDICTION  " .. status else "PREDICTION", status or "" } do
                if canvas.text_size(words, { size = theme.small_size }) <= left_room then
                    canvas.text(24, 14, words, theme.secondary, { size = theme.small_size, align_y = 0.5 })
                    break
                end
            end
            local margin_text = string.format("margin +%.1f%%", (top_prob - second_prob) * 100.0)
            if canvas.text_size(margin_text, { mono = true, size = theme.small_size }) <= left_room then
                canvas.text(24, 33, margin_text, theme.faint, { mono = true, size = theme.small_size, align_y = 0.5 })
            end
            local digit_right = pct_right - canvas.text_size(pct_text, { mono = true, size = pct_size }) - 8
            canvas.text(digit_right, 23, digit_text, theme.accent, { mono = true, size = digit_size, align_x = 1.0, align_y = 0.5 })
            canvas.text(pct_right, 23, pct_text, theme.text, { mono = true, size = pct_size, align_x = 1.0, align_y = 0.5 })
        elseif missing or has_ink then
            canvas.circle_filled(12, 23, 4.0, theme.status_wait)
            local wait = if missing then NO_RESULT elseif connected then WAIT_RESULT else WAIT_RUN
            canvas.text(24, 23, wait, theme.secondary, { align_y = 0.5 })
        elseif can_draw then
            -- An empty pad waits for the person, thus it has no wait mark.
            local hint = "Draw a digit or select a stamp"
            -- A box that is too narrow for the text keeps its first part.
            if 12 + canvas.text_size(hint) > w then hint = "Draw a digit" end
            canvas.text(12, 23, hint, theme.secondary, { align_y = 0.5 })
            canvas.text_size(WAIT_RUN)
            canvas.text_size(WAIT_RESULT)
        end
        if updating then canvas.rect_filled(1, banner_h - 3, w - 2, 2, theme.status_wait) end
        canvas.finish()

        ui.set_cursor_pos(bars_x, bars_y)
        ui.separator()

        ui.text("Probabilities")
        local step: number? = if probs then sources.tensor_step("eval_result") else nil
        if step ~= nil and step >= 0 then
            -- The step tells which weights gave the result. A narrow panel gives it its own line, because the edge of
            -- the panel can cut a digit.
            local label = string.format("Step %d", step)
            if ui.text_width("Probabilities") + theme.space_2 + ui.text_width(label) <= avail_w then
                ui.same_line(0, theme.space_2)
            end
            ui.text_muted(label)
        end
        if missing and probs then ui.text_muted(NO_RESULT) end

        local _, rem_h = ui.avail_size()
        local bars_h = math.max(32, math.floor(rem_h) - 2)
        if probs then
            canvas.begin("probs_bars", w, bars_h)
            local digit_width = canvas.text_size("8", { size = theme.small_size })
            class_bars.draw(0, 0, w, bars_h, probs, { index_base = 0, pred_class = top_digit, orientation = "vertical", max_bars = 10, min_bar_width = digit_width + theme.space_1 })
            canvas.finish()
        elseif read_only then
            ui.text_muted(READ_ONLY)
        elseif has_ink and not missing then
            ui.progress_bar(0, WAIT_PROBABILITIES)
        elseif not missing then
            ui.text_width(WAIT_PROBABILITIES)
        end
    end,
}
