// A frame that passes its budget for native memory stops, and the panel keeps its last good frame.
#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_imgui_internal.h"
#include "runtime/interface_engine/ui_limits.h"
#include "../../../../tests/support/interface_engine/headless_imgui.h"
#include "../../../../tests/support/interface_engine/imgui_error_counter.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

using caliper_ui::test::draw_data_has_color;
using caliper_ui::test::draw_memory_frame;
using caliper_ui::test::HeadlessImGui;
using caliper_ui::test::ImGuiErrorCounter;

namespace {

// A scene provider that accepts every viewport and stages nothing; the backend counts staged bytes.
class MemoryGuardSceneProvider final : public caliper_ui::UiSceneProvider {
public:
    BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2, const caliper_ui::UiSceneOpts&,
                               const caliper_ui::UiCanvasInput& canvas_input,
                               const caliper_ui::UiLookColors&) override {
        BeginResult res;
        res.ok = true;
        res.input.canvas = canvas_input;
        return res;
    }
    void stage_points(std::string_view, const caliper_ui::UiScenePoints&) override {}
    void stage_lines(std::string_view, const caliper_ui::UiSceneLines&) override {}
    std::pair<float, float> world_to_pixels(double x, double y, double) const override {
        return {static_cast<float>(x), static_cast<float>(y)};
    }
    std::tuple<double, double, double> pixels_to_world(float px, float py, double z) const override {
        return {px, py, z};
    }
    caliper_ui::UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
    void abort_viewport() override {}
};

}  // namespace

TEST_CASE("ui_piece: the frame host memory guard counts the native data of a frame and keeps the last good frame") {
    // The removed per-frame counts are replaced by a budget in bytes for the native memory that one frame
    // allocates (draw lists, textures, staged scene data, state values). Each heavy frame below stays inside
    // the Luau heap but passes a 16 MiB frame budget with native data.
    HeadlessImGui ui(/*renderer_has_textures=*/true);
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;  // As the Metal, Vulkan and WebGPU renderers.
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
    caliper_ui::UiFrameLimits lim;
    lim.max_frame_host_bytes = 16u * 1024u * 1024u;
    MemoryGuardSceneProvider scenes;

    std::string heavy;
    SUBCASE("a plot of very many points") {
        heavy = R"luau(
        local ys: { number } = table.create(50000, 0.0)
        for i = 1, 50000 do ys[i] = math.sin(i * 0.01) end
        if plot.begin("many", { width = 400, height = 200, x_min = 0, x_max = 50000, y_min = -1, y_max = 1 }) then
            for _k = 1, 40 do plot.line("s", ys) end
            plot.finish()
        end)luau";
    }
    SUBCASE("many distinct images") {
        heavy = R"luau(
        local values: { number } = table.create(65536, 0.5)
        local t: TensorData = { shape = { 256, 256 }, dtype = "f32", values = values }
        for k = 1, 64 do
            local _i = ui.image("img" .. tostring(k), t, { width = 16, height = 16, min = -k, max = 1 })
        end)luau";
    }
    SUBCASE("many scene batches") {
        heavy = R"luau(
        local xs: { number } = table.create(100000, 0.5)
        local ys: { number } = table.create(100000, 0.5)
        if scene.begin("many", 300, 200) then
            for k = 1, 30 do scene.points("p" .. tostring(k), { xs = xs, ys = ys }) end
            scene.finish()
        end)luau";
    }
    SUBCASE("a very large state value") {
        heavy = R"luau(
        local big: { number } = table.create(100000, 1.0)
        for k = 1, 12 do state.set("big" .. tostring(k), big) end)luau";
    }
    CAPTURE(heavy);
    const std::string src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        canvas.begin("ok", 180, 80)
        canvas.rect_filled(4, 4, 40, 20, 0xFF3377AA)
        canvas.finish()
        if ctx.frame == 2 then)luau" + heavy + R"luau(
        end
    end,
}
)luau";

    caliper_ui::UiPanelHost host;
    host.set_scene_provider(&scenes);
    host.set_piece("prog_mem", "sha256:mem", src, lim);
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

    const auto out1 = draw_memory_frame(ui, host, 1, look);
    REQUIRE_MESSAGE(out1.error.ok(), out1.error.code << ": " << out1.error.message);

    const auto out2 = draw_memory_frame(ui, host, 2, look);
    CHECK(out2.error.code == caliper_codes::kProgramUiOverMemory);
    CHECK(out2.kept_last_good_frame);
    CHECK_FALSE(out2.error_card);
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF3377AAu));
    CHECK_MESSAGE(errors.count == 0, errors.first_message);
}

namespace {

// Frame 1 draws a marker; frame 2 runs `heavy` and must be refused with program.ui_over_memory while the
// panel keeps frame 1. Returns frame 2.
caliper_ui::UiPanelDrawOutput run_heavy_second_frame(const std::string& heavy, const caliper_ui::UiFrameLimits& lim,
                                                     caliper_ui::UiFrameInput base = {}) {
    HeadlessImGui ui(/*renderer_has_textures=*/true);
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;  // As the Metal, Vulkan and WebGPU renderers.
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
    const std::string src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        canvas.begin("ok", 180, 80)
        canvas.rect_filled(4, 4, 40, 20, 0xFF3377AA)
        canvas.finish()
        if ctx.frame == 2 then)luau" + heavy + R"luau(
        end
    end,
}
)luau";
    caliper_ui::UiPanelHost host;
    host.set_piece("prog_heavy", "sha256:heavy", src, lim);
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);
    caliper_ui::UiPanelDrawOutput out;
    for (std::uint64_t frame = 1; frame <= 2; ++frame) {
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
        ImGui::Begin("Heavy Host");
        caliper_ui::UiFrameInput in = base;
        in.panel_id = "p_heavy";
        in.frame = frame;
        out = host.draw(ImVec2(10.0f, 20.0f), ImVec2(620.0f, 460.0f), in, look);
        ImGui::End();
        ui.end_frame();
        if (frame == 1)
            REQUIRE_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
    }
    CHECK(out.error.code == caliper_codes::kProgramUiOverMemory);
    CHECK(out.kept_last_good_frame);
    CHECK_FALSE(out.error_card);
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF3377AAu));
    CHECK_MESSAGE(errors.count == 0, errors.first_message);
    return out;
}

caliper_ui::UiFrameLimits small_frame_budget() {
    caliper_ui::UiFrameLimits lim;
    lim.max_frame_host_bytes = 16u * 1024u * 1024u;
    return lim;
}

}  // namespace

TEST_CASE("ui_piece: host calls that table.sort makes without a Luau interrupt are each checked") {
    // table.sort calls the comparator from C, so no interrupt runs between the calls; require_frame
    // checks before each host call. Without that check, this frame draws until the heap fails.
    run_heavy_second_frame(R"luau(
        local t: { number } = table.create(100000, 0)
        for i = 1, 100000 do t[i] = (i * 7919) % 100000 end
        if plot.begin("sorted", { width = 300, height = 200, x_min = 0, x_max = 1, y_min = 0, y_max = 100000 }) then
            table.sort(t, plot.hline :: any)
            plot.finish()
        end)luau", small_frame_budget());
}

TEST_CASE("ui_piece: widget records count the bytes of their labels") {
    // Buttons out of view draw nothing, but each record keeps its 64 KiB label. The text of one call
    // (64 KiB, about 6 MiB of quads) stays inside the 16 MiB budget; the records pass it.
    run_heavy_second_frame(R"luau(
        local label = string.rep("x", 65536)
        ui.scroll("list", 300, 200, function()
            for _i = 1, 400 do
                local _pressed = ui.button(label)
            end
        end))luau", small_frame_budget());
}

TEST_CASE("ui_piece: a text call reserves the bytes of its quads before it draws") {
    // 200,000 bytes of text reserve about 18 MiB of vertices and indices, more than the 16 MiB budget.
    const auto out = run_heavy_second_frame(R"luau(
        ui.text(string.rep("x", 200000)))luau", small_frame_budget());
    REQUIRE(out.guard_usage.count("frame_host_bytes") == 1);
    CHECK(out.guard_usage.at("frame_host_bytes").used <= out.guard_usage.at("frame_host_bytes").limit);
}

TEST_CASE("ui_piece: a source plot reserves its rows before it copies them") {
    // 200,000 rows reserve one quad and two doubles each, about 21 MiB, more than the 16 MiB budget.
    std::vector<float> data(200000 * 2, 0.5f);
    caliper_ui::UiFrameInput base;
    auto& raw = base.raw_sources["src"];
    raw.source_id = "src";
    raw.dtype = caliper_ui::UiRawDType::f32;
    raw.shape = {200000, 2};
    raw.data = reinterpret_cast<const std::uint8_t*>(data.data());
    raw.byte_len = data.size() * sizeof(float);
    const auto out = run_heavy_second_frame(R"luau(
        if plot.begin("rows", { width = 300, height = 200, x_min = 0, x_max = 1, y_min = 0, y_max = 1 }) then
            plot.scatter("pts", "src")
            plot.finish()
        end)luau", small_frame_budget(), base);
    REQUIRE(out.guard_usage.count("frame_host_bytes") == 1);
    CHECK(out.guard_usage.at("frame_host_bytes").used <= out.guard_usage.at("frame_host_bytes").limit);
}

TEST_CASE("ui_piece: the largest plots that main allows draw inside the frame host budget and are kept") {
    // A source scatter at the full row clamp (1,048,576 rows) and a 1024 x 1024 array heatmap both drew on
    // main. They must draw inside the 128 MiB frame budget, and a later failed frame must keep them. With
    // circle markers the scatter needs about 1.2 GB, thus it draws each point as one filled quad.
    HeadlessImGui ui;
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;  // As the Metal, Vulkan and WebGPU renderers.
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
    constexpr std::size_t kRows = caliper_ui::limits::kPlotPointsMax;
    std::vector<float> data(kRows * 2);
    for (std::size_t i = 0; i < kRows; ++i) {
        data[2 * i] = static_cast<float>(i);
        data[2 * i + 1] = static_cast<float>(i % 1000);
    }
    caliper_ui::UiFrameInput base;
    auto& raw = base.raw_sources["src"];
    raw.source_id = "src";
    raw.dtype = caliper_ui::UiRawDType::f32;
    raw.shape = {static_cast<std::int64_t>(kRows), 2};
    raw.data = reinterpret_cast<const std::uint8_t*>(data.data());
    raw.byte_len = data.size() * sizeof(float);

    std::string body;
    SUBCASE("source scatter at the full row clamp") {
        body = R"luau(
        if plot.begin("rows", { width = 600, height = 400, x_min = 0, x_max = 1048576, y_min = 0, y_max = 1000 }) then
            plot.scatter("pts", "src")
            plot.finish()
        end)luau";
    }
    SUBCASE("1024 x 1024 array heatmap") {
        body = R"luau(
        -- Varying values: ImPlot draws almost nothing for a heatmap whose values are all equal.
        local cells: { number } = table.create(1048576, 0.5)
        for i = 1, 1048576 do cells[i] = (i % 97) / 97 end
        if plot.begin("cells", { width = 600, height = 400, x_min = 0, x_max = 1024, y_min = 0, y_max = 1024 }) then
            plot.heatmap("map", cells, 1024, 1024)
            plot.finish()
        end)luau";
    }
    CAPTURE(body);
    const std::string src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        canvas.begin("ok", 180, 80)
        canvas.rect_filled(4, 4, 40, 20, 0xFF3377AA)
        canvas.finish()
)luau" + body + R"luau(
        if ctx.frame == 2 then
            local _big = buffer.create(65 * 1024 * 1024)
        end
    end,
}
)luau";
    caliper_ui::UiPanelHost host;
    host.set_piece("prog_largest", "sha256:largest", src);
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);
    for (std::uint64_t frame = 1; frame <= 2; ++frame) {
        CAPTURE(frame);
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(800.0f, 600.0f));
        ImGui::Begin("Largest Host");
        caliper_ui::UiFrameInput in = base;
        in.panel_id = "p_largest";
        in.frame = frame;
        const auto out = host.draw(ImVec2(0.0f, 0.0f), ImVec2(780.0f, 580.0f), in, look);
        ImGui::End();
        ui.end_frame();
        if (frame == 1) {
            REQUIRE_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
            REQUIRE(out.guard_usage.count("frame_host_bytes") == 1);
            MESSAGE("frame host bytes: " << out.guard_usage.at("frame_host_bytes").used << " of "
                    << out.guard_usage.at("frame_host_bytes").limit << ", vertices " << ImGui::GetDrawData()->TotalVtxCount);
            CHECK(out.guard_usage.at("frame_host_bytes").used <= out.guard_usage.at("frame_host_bytes").limit);
            // At least one quad for each point or cell, and far less than a circle (50 vertices).
            CHECK(ImGui::GetDrawData()->TotalVtxCount >= 4 * 1048576);
            CHECK(ImGui::GetDrawData()->TotalVtxCount < 5 * 1048576);
        } else {
            CHECK(out.error.code == caliper_codes::kProgramUiOverMemory);
            CHECK(out.kept_last_good_frame);
            CHECK_FALSE(out.error_card);
        }
    }
    CHECK_MESSAGE(errors.count == 0, errors.first_message);
}

namespace {

// Vertices that one frame of a piece with the draw body `body` draws with the given frame budget.
int budget_frame_vertices(const std::string& body, const nlohmann::json& states, std::size_t budget,
                          std::string* error_code = nullptr) {
    HeadlessImGui ui;
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
    caliper_ui::UiFrameLimits lim;
    lim.max_frame_host_bytes = budget;
    caliper_ui::UiPanelHost host;
    host.set_piece("budget_frame", "sha256:budget_frame",
                   "--!strict\nreturn { draw = function(_ctx: UiContext): ()\n" + body + "\nend }\n", lim);
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    ui.new_frame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
    ImGui::Begin("Budget Host");
    caliper_ui::UiFrameInput in;
    in.panel_id = "p_budget";
    in.frame = 1;
    in.states = states;
    const auto out = host.draw(ImVec2(0.0f, 0.0f), ImVec2(620.0f, 460.0f), in, look);
    ImGui::End();
    ui.end_frame();
    if (error_code) *error_code = out.error.code;
    return ImGui::GetDrawData()->TotalVtxCount;
}

// Points on three rows of a unit plot, so that ImPlot culls none of them.
constexpr const char* kPointsFn = R"luau(
    local function pts(n: number): ({ number }, { number })
        local xs: { number } = table.create(n, 0.0)
        local ys: { number } = table.create(n, 0.0)
        for i = 1, n do xs[i] = (i % 1000) / 1000 ys[i] = (i // 1000) / 1000 end
        return xs, ys
    end)luau";

// Vertices that one frame draws with the given frame budget: a scatter of `filler` points (none
// when 0), then a scatter of `n` points.
int scatter_frame_vertices(int n, std::size_t budget, std::string* error_code = nullptr, int filler = 0) {
    return budget_frame_vertices(std::string(kPointsFn) + R"luau(
    local filler = state.get("filler") :: number
    if plot.begin("pts", { width = 400, height = 300, x_min = 0, x_max = 1, y_min = 0, y_max = 1 }) then
        if filler > 0 then
            local fx, fy = pts(filler)
            plot.scatter("filler", fx, fy)
        end
        local xs, ys = pts(state.get("n") :: number)
        plot.scatter("s", xs, ys)
        plot.finish()
    end)luau", nlohmann::json{{"n", n}, {"filler", filler}}, budget, error_code);
}

}  // namespace

TEST_CASE("ui_piece: a scatter keeps its circles below the switch count and draws one quad for each point above it") {
    // With a 4 MiB frame budget, 1,000 or 2,000 circles fit (1,184 bytes each with the copies), while
    // 20,000 or 30,000 circles would not; those points draw as one filled quad each (108 bytes).
    constexpr std::size_t kBudget = 4u * 1024u * 1024u;
    const int circles_a = scatter_frame_vertices(1000, kBudget);
    const int circles_b = scatter_frame_vertices(2000, kBudget);
    CHECK((circles_b - circles_a) == 1000 * 50);  // ImPlot circle: 10 fill and 40 outline vertices.
    const int quads_a = scatter_frame_vertices(20000, kBudget);
    const int quads_b = scatter_frame_vertices(30000, kBudget);
    CHECK((quads_b - quads_a) == 10000 * 4);  // One quad: 4 vertices.
}

TEST_CASE("ui_piece: a scatter that does not fit even as quads fails before it allocates") {
    std::string code;
    const int vertices = scatter_frame_vertices(20000, 1u * 1024u * 1024u, &code);
    CHECK(code == caliper_codes::kProgramUiOverMemory);
    CHECK(vertices < 20000);  // Neither circles nor quads reached the draw list.
}

TEST_CASE("ui_piece: the marks of a scatter and the labels of a heatmap depend only on their own data") {
    // A scatter of 2,000 points draws circles in a 4 MiB budget (1,184 bytes for each point). Drawn
    // after a scatter of 1,800 circles, the two together pass the budget. The second scatter keeps its
    // circles, as when it draws alone, thus the frame fails before it allocates; it never switches to
    // quads because of what the frame drew before it.
    constexpr std::size_t kBudget = 4u * 1024u * 1024u;
    std::string code;
    const int alone_a = scatter_frame_vertices(1000, kBudget, &code, /*filler=*/500);
    REQUIRE(code.empty());
    const int alone_b = scatter_frame_vertices(2000, kBudget, &code, /*filler=*/500);
    REQUIRE(code.empty());
    CHECK((alone_b - alone_a) == 1000 * 50);  // Circles: 10 fill and 40 outline vertices for each point.
    scatter_frame_vertices(2000, kBudget, &code, /*filler=*/1800);
    CHECK(code == caliper_codes::kProgramUiOverMemory);

    // A 30 x 30 heatmap with cell labels needs about 2.7 MiB (2,960 bytes for each cell) and keeps its
    // labels alone. After the scatter of 1,800 circles it keeps them too, and the frame fails.
    const std::string heatmap = std::string(kPointsFn) + R"luau(
    local filler = state.get("filler") :: number
    local cells: { number } = table.create(900, 0.0)
    for i = 1, 900 do cells[i] = (i % 97) / 97 end
    -- The heatmap spans 0 to 30 on both axes, one unit for each cell; the filler points lie in the first cell.
    if plot.begin("map", { width = 400, height = 300, x_min = 0, x_max = 30, y_min = 0, y_max = 30 }) then
        if filler > 0 then
            local fx, fy = pts(filler)
            plot.scatter("filler", fx, fy)
        end
        plot.heatmap("cells", cells, 30, 30, { label_format = "%.2f" })
        plot.finish()
    end)luau";
    const int labels = budget_frame_vertices(heatmap, nlohmann::json{{"filler", 0}}, kBudget, &code);
    REQUIRE(code.empty());
    CHECK(labels > 900 * 4 * 3);  // Each cell draws its quad and the glyph quads of a label such as "0.52".
    budget_frame_vertices(heatmap, nlohmann::json{{"filler", 1800}}, kBudget, &code);
    CHECK(code == caliper_codes::kProgramUiOverMemory);
}

TEST_CASE("ui_piece: a long text without wrapping reserves only the lines that its panel shows") {
    // Dear ImGui draws a long text without wrapping one visible line at a time and reserves nothing for
    // the other lines. 20,000 lines of 100 bytes (2 MB) would reserve about 184 MB as one block; the
    // visible lines need far less than the 16 MiB budget, as on main. A wrapped text of the same size
    // reserves every byte, because Dear ImGui reserves it from its first visible line to its end.
    const std::string body = R"luau(
    local line = string.rep("x", 99) .. "\n"
    local text = string.rep(line, 20000)
    if state.get("mono") :: boolean then ui.text_mono(text) else ui.text(text) end)luau";
    std::string code;
    const int mono = budget_frame_vertices(body, nlohmann::json{{"mono", true}}, 16u * 1024u * 1024u, &code);
    CHECK_MESSAGE(code.empty(), code);
    CHECK(mono > 0);
    budget_frame_vertices(body, nlohmann::json{{"mono", false}}, 16u * 1024u * 1024u, &code);
    CHECK(code == caliper_codes::kProgramUiOverMemory);
}

TEST_CASE("ui_piece: the bytes that a reserved call draws never pass its reservation") {
    // Each estimate that UiVm reserves before a call is checked against what Dear ImGui and ImPlot
    // really add to the draw list, so that a reservation cannot understate again.
    HeadlessImGui ui;
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    ui.new_frame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
    ImGui::Begin("Reservation Host");
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
    std::vector<caliper_ui::UiWidgetRect> widgets;
    caliper_ui::ImGuiUiBackend backend(look, ImVec2(0.0f, 0.0f), ImVec2(640.0f, 480.0f), widgets);
    const std::size_t quad = backend.quad_bytes();
    CHECK(quad == 4 * sizeof(ImDrawVert) + 6 * sizeof(ImDrawIdx));
    struct Size { int vtx; int idx; };
    auto size_now = [] {
        const ImDrawList* dl = ImGui::GetWindowDrawList();
        return Size{dl->VtxBuffer.Size, dl->IdxBuffer.Size};
    };
    auto bytes_since = [&](Size before) {
        const Size now = size_now();
        return static_cast<std::size_t>(now.vtx - before.vtx) * sizeof(ImDrawVert) +
               static_cast<std::size_t>(now.idx - before.idx) * sizeof(ImDrawIdx);
    };

    constexpr std::size_t kN = 1000;
    std::vector<double> xs(kN), ys(kN);
    for (std::size_t i = 0; i < kN; ++i) {
        xs[i] = static_cast<double>(i) / kN;
        ys[i] = static_cast<double>(i % 37) / 37.0;
    }
    caliper_ui::UiPlotOptions popts;
    popts.width = 400.0f;
    popts.height = 300.0f;
    popts.x_min = 0.0;
    popts.x_max = 1.0;
    popts.y_min = 0.0;
    popts.y_max = 1.0;
    REQUIRE(backend.plot_begin("reserve", popts));

    SUBCASE("scatter with circles") {
        caliper_ui::UiPlotSpec style;
        const Size before = size_now();
        backend.plot_scatter("c", xs.data(), ys.data(), kN, style);
        CHECK(bytes_since(before) <= kN * backend.marker_bytes(style, /*scatter=*/true));
    }
    SUBCASE("scatter with compact markers is exactly one quad for each point") {
        caliper_ui::UiPlotSpec style;
        style.compact_markers = true;
        const Size before = size_now();
        backend.plot_scatter("q", xs.data(), ys.data(), kN, style);
        CHECK(size_now().vtx - before.vtx == static_cast<int>(4 * kN));
        CHECK(size_now().idx - before.idx == static_cast<int>(6 * kN));
        CHECK(bytes_since(before) == kN * backend.marker_bytes(style, /*scatter=*/true));
    }
    SUBCASE("line plot") {
        const Size before = size_now();
        backend.plot_line("l", xs.data(), ys.data(), kN);
        CHECK(bytes_since(before) <= kN * quad);
    }
    SUBCASE("line plot with markers") {
        caliper_ui::UiPlotSpec style;
        style.marker = "circle";
        const Size before = size_now();
        backend.plot_line_ex("lm", xs.data(), ys.data(), kN, style);
        CHECK(bytes_since(before) <= kN * (quad + backend.marker_bytes(style, /*scatter=*/false)));
    }
    SUBCASE("heatmap, with and without cell labels") {
        constexpr int kSide = 40;
        std::vector<double> cells(kSide * kSide);
        for (std::size_t i = 0; i < cells.size(); ++i) cells[i] = static_cast<double>(i % 97) / 97.0;
        caliper_ui::UiHeatmapOptions hopts;
        hopts.x_min = 0.0; hopts.x_max = 1.0; hopts.y_min = 0.0; hopts.y_max = 1.0;
        Size before = size_now();
        backend.plot_heatmap("h", cells.data(), kSide, kSide, hopts);
        CHECK(bytes_since(before) <= cells.size() * quad);
        hopts.label_format = "%.2f";
        before = size_now();
        backend.plot_heatmap("hl", cells.data(), kSide, kSide, hopts);
        CHECK(bytes_since(before) <= cells.size() * 32 * quad);
    }
    backend.plot_finish();

    SUBCASE("text") {
        const std::string text(2000, 'x');
        const Size before = size_now();
        CHECK(backend.text_bytes(text, false) == text.size() * quad);
        backend.text(text, false, false);
        CHECK(bytes_since(before) <= text.size() * quad);
    }
    SUBCASE("long text without wrapping") {
        std::string text;
        for (int i = 0; i < 20000; ++i) text += std::string(99, 'x') + "\n";
        const std::size_t reserved = backend.text_bytes(text, /*mono=*/true);
        CHECK(reserved < text.size() * quad / 100);  // Only the visible lines and two more on each side.
        const Size before = size_now();
        backend.text(text, false, /*mono=*/true);
        CHECK(bytes_since(before) > 0);
        CHECK(bytes_since(before) <= reserved);
    }
    SUBCASE("long text that the edge of the window cuts") {
        std::string text;
        for (int i = 0; i < 2000; ++i) text += std::string(999, 'x') + "\n";
        const std::size_t reserved = backend.text_bytes(text, /*mono=*/true);
        CHECK(reserved < text.size() * quad / 10);
        const Size before = size_now();
        backend.text(text, false, /*mono=*/true);
        CHECK(bytes_since(before) > 0);
        CHECK(bytes_since(before) <= reserved);
    }
    ImGui::End();
    ui.end_frame();
}

TEST_CASE("ui_piece: a large frame inside the memory budget draws and is kept as the last good frame") {
    // 60,000 rectangles give more than 524,288 vertices, which the removed kept-frame cap refused to copy.
    HeadlessImGui ui;
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;  // As the Metal, Vulkan and WebGPU renderers.
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
    const std::string src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        canvas.begin("large", 600, 400)
        for i = 0, 59999 do
            canvas.rect_filled((i % 300) * 2, (i // 300) * 2, 2, 2, 0xFF3377AA)
        end
        canvas.finish()
        if ctx.frame == 2 then
            local _big = buffer.create(65 * 1024 * 1024)
        end
    end,
}
)luau";
    caliper_ui::UiPanelHost host;
    host.set_piece("prog_large", "sha256:large", src);
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

    const auto out1 = draw_memory_frame(ui, host, 1, look);
    REQUIRE_MESSAGE(out1.error.ok(), out1.error.code << ": " << out1.error.message);
    REQUIRE(ImGui::GetDrawData() != nullptr);
    CHECK(ImGui::GetDrawData()->TotalVtxCount > 524288);

    const auto out2 = draw_memory_frame(ui, host, 2, look);
    CHECK(out2.error.code == caliper_codes::kProgramUiOverMemory);
    CHECK(out2.kept_last_good_frame);
    CHECK_FALSE(out2.error_card);
    CHECK(draw_data_has_color(ImGui::GetDrawData(), 0xFF3377AAu));
    CHECK_MESSAGE(errors.count == 0, errors.first_message);
}
