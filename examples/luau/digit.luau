--!strict
local pixels: { number } = table.create(784, 0.0)
local dirty = true -- Submit the blank image on the first frame.

local function submit_digit(): ()
    local normalized: { number } = table.create(784, 0.0)
    for i = 1, 784 do
        normalized[i] = (pixels[i] - 0.1307) / 0.3081
    end
    cmd.run("run.eval", { shape = { 1, 1, 28, 28 }, values = normalized })
end

return {
    draw = function(_ctx: UiContext): ()
        if dirty then
            submit_digit()
            dirty = false
        end
        local probs = sources.tensor("probs")
        if probs then
            ui.text_mono(string.format("classes: %d", #probs.values))
        end
    end,
}
