--!strict
local handle_x = 0.5
local handle_y = 0.5

return {
    draw = function(_ctx: UiContext): ()
        if scene.begin("view", 0, 320, { half_height = 1.5 }) then
            scene.points("cloud", { xs = { -0.5, 0.0, 0.5 }, ys = { -0.2, 0.4, 0.1 }, size = 6 })
            local drag: DragState
            handle_x, handle_y, drag = canvas.drag("handle", handle_x, handle_y, {
                space = "world",
                z = 0,
                radius = 10,
            })
            local col: number = if drag.active then theme.warning else theme.accent
            canvas.circle_filled(handle_x, handle_y, 6, col, {
                space = "world",
                z = 0,
                screen_space = true,
                id = "handle",
            })
            local inp = scene.finish()
            if inp.pick and inp.pick.index ~= nil then
                picks.select({ entity = inp.pick.entity, index = inp.pick.index })
            end
        end
    end,
}
