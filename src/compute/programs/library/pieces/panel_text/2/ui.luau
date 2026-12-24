--!strict
-- Library component panel_text@2: Sternbild text and bound-value panel.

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

local function wrap_lines(text: string, max_width: number, opts: CanvasTextOpts): { string }
    local out: { string } = {}
    if text == "" then
        return out
    end
    for para in string.gmatch(text .. "\n", "(.-)\n") do
        if para == "" then
            table.insert(out, "")
        else
            local cur = ""
            for word in string.gmatch(para, "%S+") do
                local trial = if cur == "" then word else (cur .. " " .. word)
                local tw, _ = canvas.text_size(trial, opts)
                if cur ~= "" and tw > max_width then
                    table.insert(out, cur)
                    cur = word
                else
                    cur = trial
                end
            end
            if cur ~= "" then
                table.insert(out, cur)
            end
        end
    end
    return out
end

local function draw(ctx: UiContext): ()
    if ctx.width <= 1 or ctx.height <= 1 then
        return
    end

    local props = ctx.props
    local bound = prop_bool(props, "bound", false)
    local text = prop_string(props, "text", if props == nil then "Metric" else "")
    local has_value = prop_bool(props, "has_value", props == nil)
    local value_str = prop_string(props, "value", if props == nil then "0.42" else "")
    local bound_value = prop_string(props, "bound_value", "")

    local th = theme
    local s = th.text_scale
    canvas.begin("##panel.text", ctx.width, ctx.height)

    local y = 0
    if bound then
        if text ~= "" and y + th.ui_size <= ctx.height then
            canvas.text(0, y, text, th.secondary, { mono = false, size = th.ui_size })
            y = y + th.ui_size + 6 * s
        end
        local big = math.round(th.mono_size * 1.6)
        if bound_value ~= "" and y + big <= ctx.height then
            canvas.text(0, y, bound_value, th.text, { mono = true, size = big })
        end
        canvas.finish()
        return
    end

    if text ~= "" then
        local sz = math.round(th.ui_size * (if has_value then 1.0 else 1.25))
        local opts: CanvasTextOpts = { mono = false, size = sz }
        local char_w, _ = canvas.text_size("0", opts)
        local wrap = math.min(ctx.width, math.max(1, char_w * 80))
        local lines = wrap_lines(text, wrap, opts)
        local col = if has_value then th.secondary else th.text
        for _, line in ipairs(lines) do
            if y + sz > ctx.height then
                break
            end
            if line ~= "" then
                canvas.text(0, y, line, col, opts)
            end
            y = y + sz
        end
        y = y + 8 * s
    end

    if has_value then
        local big = math.round(th.mono_size * 2.6)
        if value_str ~= "" and y + big <= ctx.height then
            canvas.text(0, y, value_str, th.text, { mono = true, size = big })
        end
    end

    canvas.finish()
end

return {
    draw = draw,
}
