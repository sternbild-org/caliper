--!strict
return {
    draw = function(_ctx: UiContext): ()
        ui.area("bg", 0, 0, 1, 1, { order = 0 }, function()
            local aw, ah = ui.avail_size()
            canvas.begin("stage", aw, ah)
            canvas.rect_filled(0, 0, aw, ah, theme.deep)
            canvas.finish()
        end)
        ui.area("inset_scene", 0.56, 0.04, 0.41, 0.46, {
            order = 10,
            bg = theme.with_alpha(theme.plate, 235),
            border = true,
            padding = 8,
        }, function()
            local sw, sh = ui.avail_size()
            if scene.begin("mini", sw, sh, { camera = "orbit" }) then
                scene.points("pts", { xs = { -0.4, 0.4 }, ys = { -0.2, 0.3 }, zs = { 0.0, 0.2 }, size = 6 })
                scene.finish()
            end
        end)
    end,
}
