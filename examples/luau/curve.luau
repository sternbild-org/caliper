--!strict
local handle_x = 120.0
local handle_y = 60.0

return {
    draw = function(_ctx: UiContext): ()
        canvas.begin("curve_probe", 320, 180)
        canvas.rect_filled(0, 0, 320, 180, theme.deep)

        canvas.push_transform()
        canvas.translate(20, 20)
        canvas.scale(1.5, 1.5)

        local drag: DragState
        handle_x, handle_y, drag = canvas.drag("ctrl", handle_x, handle_y, {
            min_x = 10,
            max_x = 180,
            min_y = 10,
            max_y = 90,
            radius = 12,
        })
        if drag.released then
            cmd.run("run.eval", { shape = { 1, 2 }, values = { handle_x / 180.0, handle_y / 90.0 } })
        end

        canvas.begin_path()
        canvas.move_to(10, 80)
        canvas.cubic_to(handle_x, handle_y, 140, 20, 180, 80)
        canvas.stroke(theme.accent, 3.0, { cap = "round", join = "round", id = "curve" })
        local col: number = if drag.active then theme.accent else theme.warning
        canvas.circle_filled(handle_x, handle_y, 7.0, col, { id = "ctrl", hit_padding = 4 })
        canvas.pop_transform()

        local hit_id = canvas.finish()
        ui.text_mono(string.format("hit=%s handle=(%.0f, %.0f)", hit_id or "none", handle_x, handle_y))
    end,
}
