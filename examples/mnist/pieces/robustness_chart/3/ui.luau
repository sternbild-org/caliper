--!strict

-- Spatial Robustness over training: natural, random and worst-of-10 accuracy over the 512 probe digits, from the
-- demo script, which evaluates them at the probe steps and no other step. Random and worst-of-10 follow
-- Engstrom, Tran, Tsipras, Schmidt and Madry (ICML 2019), Sections 3 and 4: the random transform is one uniform
-- draw of the attack space for each digit, and worst-of-10 keeps one of ten draws by the rule of perturb_grid in the
-- reference code (a wrong draw first, then the highest loss). The script logs all three at step 0 for the untrained
-- model. The grid accuracy (a digit is right only when it is right at all 775 grid points) is measured by the Scores
-- panel while the run is paused or finished (states sr_grid_step, sr_grid_value and sr_grid_run), and the chart marks
-- it at its step. The step scrub moves the cursor on this chart. The Scores panel shows the values at that step.

local NAMES: { string } = { "Natural", "Random", "Worst Of 10", "Grid" }
local SOURCES: { string } = { "natural", "random", "worst" } -- the grid comes from the Scores panel, not a source
local GRID_MARK_PX = 16 -- the width of the grid mark (a diamond of radius 8 px)

return {
	draw = function(ctx: UiContext): ()
		local cur = cursor.get()
		local all: { SeriesData? } = {}
		for k, name in SOURCES do
			all[k] = sources.series(name)
		end
		-- The newest grid pass of the Scores panel is one point at its step, on the chart of its own run.
		local pass_step = state_typed.int("sr_grid_step", -1)
		local pass_value = state_typed.number("sr_grid_value", -1)
		local same_run = state_typed.str("sr_grid_run", "") == (ctx.run or "")
		if same_run and pass_step >= 0 and pass_value >= 0 then
			all[4] = { x = { pass_step }, y = { pass_value } }
		end

		local aw, rem_h = ui.avail_size()
		-- The x axis runs from the first to the newest kept step, with a margin at the right of one grid mark, so that
		-- the newest point and the grid mark lie inside the plot. The margin is the mark's width in steps.
		local first, last = math.huge, -math.huge
		for k = 1, #NAMES do
			local series = all[k]
			if series ~= nil then
				for i = 1, #series.x do
					first = math.min(first, series.x[i])
					last = math.max(last, series.x[i])
				end
			end
		end
		local limits: PlotOpts = {
			height = math.max(64, rem_h - 6),
			x_label = "Step",
			y_label = "Accuracy",
			y_min = 0.0,
			y_max = 1.02,
			legend = true,
		}
		if last > first then
			limits.x_min = first
			limits.x_max = last + (last - first) * GRID_MARK_PX / math.max(1, aw)
		end
		if plot.begin("Accuracy Over 512 Digits###sr_chart", limits) then
			-- A line connects only measured points, so each probe step keeps its marker. The line and its markers
			-- share one label, which gives one legend entry for each series.
			for k = 1, #SOURCES do
				local series = all[k]
				if series ~= nil and #series.x > 0 then
					plot.line(NAMES[k], series.x, series.y, { color = theme.series_color(k), line_weight = 1.6 })
					plot.scatter(NAMES[k], series.x, series.y, { color = theme.series_color(k), marker = "circle", marker_size = 2.5 })
				end
			end
			-- The grid accuracy is one measured value of another kind: a larger diamond with its own entry.
			local grid = all[4]
			if grid ~= nil and #grid.x > 0 then
				plot.scatter(NAMES[4], grid.x, grid.y, { color = theme.series_color(4), marker = "diamond", marker_size = GRID_MARK_PX / 2 })
			end
			if cur.has_history then
				plot.vline("##cursor", { cur.step }, { color = theme.accent, line_weight = 1.8 })
			end
			local clicked, cx, _cy = plot.clicked(0)
			if clicked and cur.has_history then
				cursor.set(math.max(0, math.floor(cx + 0.5)))
			end
			plot.finish()
		end
	end,
}
