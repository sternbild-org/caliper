--!strict
return {
    draw = function(_ctx: UiContext): ()
        if plot.begin("Activation Map", { width = 420, height = 360, legend = false }) then
            plot.heatmap("act", "conv_map", { colormap = "viridis", min = 0.0, max = 1.0 })
            plot.finish()
        end
        if scene.begin("cloud_vp", 420, 360, { camera = "orbit" }) then
            scene.points("cloud", {
                source = "manifold",
                x = 1,
                y = 2,
                z = 3,
                color_col = 4,
                colormap = "turbo",
                size = 2.0,
            })
            scene.finish()
        end
    end,
}
