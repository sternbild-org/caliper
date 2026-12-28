--!strict
return {
    draw = function(ctx: UiContext): ()
        local raw = state.get("ema_alpha")
        local alpha = if type(raw) == "number" then raw else (params.get("smoothing") or 0.25)
        ui.text_mono(string.format("step %d", ctx.step or 0))
        local next_alpha, changed = ui.slider("Smoothing", alpha, 0.0, 0.99)
        if changed then
            state.set("ema_alpha", next_alpha)
        end

        local series = sources.series("loss")
        if series and plot.begin("Loss", { height = 220 }) then
            plot.line("train", series.x, series.y)
            plot.finish()
        end

        if ui.button("Pause Run") then
            cmd.run("run.pause", { op = "pause" })
        end
    end,
}
