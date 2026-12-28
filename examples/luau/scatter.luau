--!strict
return {
    draw = function(_ctx: UiContext): ()
        local aw, ah = ui.avail_size()
        if plot.begin("Scatter", { width = aw, height = ah - 24, legend = false }) then
            plot.scatter("rows", "probe", { x = 1, y = 2, marker_size = 7 })
            plot.finish()
        end
        local h = picks.hovered("probe")
        local ver = picks.version("probe")
        ui.text_mono(string.format("hover=%s v=%d", h and tostring(h.key) or "none", ver))
    end,
}
