--!strict
-- Library component control_slider@2: Sternbild slider control row.
-- Renders a left-aligned muted title of at most 35% width and a right-aligned
-- numeric or integer slider widget supporting step snapping, logarithmic
-- scaling, and disabled state tooltips.

local SLIDER_LIMIT = 1e15

local standalone_value: number = 0.5

local function is_finite(v: number): boolean
    return v == v and math.abs(v) < math.huge
end

local function bounded(v: number, fallback: number): number
    if not is_finite(v) then
        return fallback
    end
    return math.clamp(v, -SLIDER_LIMIT, SLIDER_LIMIT)
end

local function snap(v: number, lo: number, step: number?): number
    if step == nil or not is_finite(step) or step <= 0 then
        return v
    end
    return lo + math.round((v - lo) / step) * step
end

local function same(a: number, b: number): boolean
    return math.abs(a - b) <= 1e-12 * math.max(1.0, math.max(math.abs(a), math.abs(b)))
end

local function prop_string(props: { [string]: any }?, key: string, fallback: string): string
    if props == nil then
        return fallback
    end
    local v = props[key]
    if type(v) == "string" then
        return v
    end
    return fallback
end

local function prop_number(props: { [string]: any }?, key: string, fallback: number): number
    if props == nil then
        return fallback
    end
    local v = props[key]
    if type(v) == "number" and is_finite(v) then
        return v
    end
    return fallback
end

local function prop_optional_number(props: { [string]: any }?, key: string): number?
    if props == nil then
        return nil
    end
    local v = props[key]
    if type(v) == "number" and is_finite(v) then
        return v
    end
    return nil
end

local function prop_bool(props: { [string]: any }?, key: string, fallback: boolean): boolean
    if props == nil then
        return fallback
    end
    local v = props[key]
    if type(v) == "boolean" then
        return v
    end
    return fallback
end

local function draw(ctx: UiContext): ()
    if ctx.width <= 1 or ctx.height <= 1 then
        return
    end

    local props = ctx.props
    local has_props = props ~= nil

    local title = prop_string(props, "title", "Slider")
    local bind_kind = prop_string(props, "bind_kind", if has_props then "value" else "")
    local bind_name = prop_string(props, "bind_name", prop_string(props, "id", "value"))
    local lo = bounded(prop_number(props, "min", 0.0), 0.0)
    local hi = bounded(prop_number(props, "max", math.max(lo + 1.0, 1.0)), lo + 1.0)
    local shown = bounded(
        prop_number(props, "value", if has_props then lo else standalone_value),
        lo
    )
    local step = prop_optional_number(props, "step")
    local log_scale = prop_bool(props, "log", false)
    local integer = prop_bool(props, "integer", false)
    local disabled = prop_bool(props, "disabled", false)
    local disabled_reason = prop_string(props, "disabled_reason", "")

    if log_scale and lo <= 0 then
        log_scale = false
    end
    if hi <= lo then
        hi = lo + 1.0
    end

    local pad = math.round((theme.space_1 + theme.space_2) * 0.5)
    local frame_h = ui.frame_height()
    local line_h = ui.text_line_height()
    local y = math.round(math.max(0, (ctx.height - frame_h) * 0.5))
    local title_want = ui.text_width(title) + 2 * pad
    local title_w = math.min(title_want, math.max(0, ctx.width * 0.35))
    local widget_x = pad + title_w
    local widget_w = math.max(1, ctx.width - pad - widget_x)

    if title ~= "" then
        ui.set_cursor_pos(pad, y + (frame_h - line_h) * 0.5)
        ui.text_muted(title, title_w - pad)
    end

    local fmt = if integer then "%.0f" else "%.4g"
    if log_scale and not integer then
        local digits = math.clamp(math.ceil(-math.log10(lo)) + 1, 3, 12)
        fmt = string.format("%%.%dg", digits)
    end

    ui.set_cursor_pos(widget_x, y)
    ui.set_next_width(widget_w)

    local slider_shown = if integer then math.round(shown) else shown
    local next_val = slider_shown
    local raw_changed = false
    local done = false

    ui.disabled(disabled, function()
        next_val, raw_changed = ui.slider(
            "##value",
            slider_shown,
            lo,
            hi,
            {
                logarithmic = log_scale,
                format = fmt,
            }
        )
        done = ui.item_deactivated_after_edit()
    end)

    if disabled then
        if disabled_reason ~= "" and ui.item_hovered(true) then
            ui.tooltip(disabled_reason)
        end
        return
    end

    local v = shown
    local changed = false
    if raw_changed then
        v = math.clamp(bounded(snap(next_val, lo, step), lo), lo, hi)
        if integer then
            v = math.round(v)
        end
        changed = not same(v, shown)
    end

    local sent = if changed then v else shown

    if not has_props or bind_kind == "" then
        if changed then
            standalone_value = sent
        end
        return
    end

    if bind_kind == "param" then
        if changed or done then
            cmd.run("run.set_param", {
                name = bind_name,
                value = sent,
                changed = changed,
                committed = done,
            })
        end
        return
    end

    if changed then
        state.set(bind_name, sent)
    end
    if done then
        cmd.run("control.commit", {
            key = bind_name,
            value = sent,
        })
    end
end

return {
    draw = draw,
}
