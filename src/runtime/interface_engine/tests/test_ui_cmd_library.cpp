// The commands of a draw keep their budget, their viewer rule and their bytes.
#include "runtime/interface_engine/ui_cmd_library.h"

#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

TEST_CASE("the viewer queues only the page command and charges both calls") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    cmd.run("run.stop")
    cmd.run("page.select", {index = 3})
end }
)luau"));
    caliper_ui::UiFrameInput input;
    input.viewer_only = true;
    input.page_command = "page.select";
    caliper_ui::test::Backend backend;
    const auto result = vm.frame(input, backend);
    REQUIRE(result.ok());
    REQUIRE(result.commands.size() == 1);
    CHECK(result.commands.front().name == input.page_command);
    CHECK(result.commands.front().args.at("index") == 3);
    CHECK(result.commands_queued == 1);
    CHECK(result.guard_usage.at("commands").used == 2);
}

TEST_CASE("ui_piece: cmd.run accepts 3x512x512 Luau buffer and source slot without expanding JSON arrays") {
    const std::string src = R"luau(
--!strict
local buf = buffer.create(3 * 512 * 512 * 4)
buffer.writef32(buf, 0, 0.25)
buffer.writef32(buf, (3 * 512 * 512 - 1) * 4, 0.75)

return {
    draw = function(_ctx: UiContext): ()
        cmd.run("run.eval", { shape = { 3, 512, 512 }, buffer = buf })
        cmd.run("run.eval", { source = "rgb_512" })
    end,
}
)luau";

    struct NullBackend final : caliper_ui::UiBackend {
        void text(std::string_view, bool, bool) override {}
        bool button(std::string_view, float, float) override { return false; }
        std::pair<double, bool> slider(std::string_view, double v, double, double) override { return {v, false}; }
        std::pair<bool, bool> checkbox(std::string_view, bool v) override { return {v, false}; }
        bool plot_begin(std::string_view, const caliper_ui::UiPlotOptions&) override { return false; }
        void plot_line(std::string_view, const double*, const double*, std::size_t) override {}
        void plot_finish() override {}
    };

    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
    NullBackend backend;
    caliper_ui::UiFrameInput input;
    input.viewer_only = false;
    const caliper_ui::UiFrameResult res = vm.frame(input, backend);
    REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
    REQUIRE(res.commands.size() == 2);

    // First command: 3x512x512 binary buffer stays out of JSON args.
    CHECK(res.commands[0].name == "run.eval");
    CHECK(res.commands[0].args == nlohmann::json{{"shape", {3, 512, 512}}});
    REQUIRE(res.commands[0].buffers.count("buffer") == 1);
    const auto& bytes = res.commands[0].buffers.at("buffer");
    REQUIRE(bytes != nullptr);
    CHECK(bytes->size() == 3u * 512u * 512u * 4u);
    float f0 = 0.0f, f_last = 0.0f;
    std::memcpy(&f0, bytes->data(), sizeof(float));
    std::memcpy(&f_last, bytes->data() + (3u * 512u * 512u - 1u) * 4u, sizeof(float));
    CHECK(f0 == doctest::Approx(0.25f));
    CHECK(f_last == doctest::Approx(0.75f));
    CHECK(res.cmd_buffer_bytes_used == 3u * 512u * 512u * 4u);

    // Second command: source slot reference passes directly.
    CHECK(res.commands[1].name == "run.eval");
    CHECK(res.commands[1].args == nlohmann::json{{"source", "rgb_512"}});
    CHECK(res.commands[1].buffers.empty());

    // Oversized buffer past max_cmd_buffer_bytes trips program.ui_over_limits and reports tripping size (> 1.0).
    caliper_ui::UiFrameLimits tight;
    tight.max_cmd_buffer_bytes = 1024;
    caliper_ui::UiVm vm2;
    REQUIRE(vm2.load(src, tight));
    const caliper_ui::UiFrameResult over = vm2.frame(input, backend);
    CHECK_FALSE(over.ok());
    CHECK(over.error.code == caliper_codes::kProgramUiOverLimits);
    CHECK(over.cmd_buffer_bytes_used == 3u * 512u * 512u * 4u);
    REQUIRE(over.guard_usage.count("cmd_buffer_bytes") == 1);
    CHECK(over.guard_usage.at("cmd_buffer_bytes").used == 3u * 512u * 512u * 4u);
    CHECK(over.guard_usage.at("cmd_buffer_bytes").ratio > 1.0);

    // Oversized flat numeric array past max_cmd_array_values reports tripping size (> 1.0) in guard_usage.
    const std::string over_arr_src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local vals: { number } = table.create(24, 1.0)
        cmd.run("run.eval", { values = vals })
    end,
}
)luau";
    caliper_ui::UiFrameLimits tight_arr;
    tight_arr.max_cmd_array_values = 16;
    caliper_ui::UiVm vm3;
    REQUIRE(vm3.load(over_arr_src, tight_arr));
    const caliper_ui::UiFrameResult over_arr = vm3.frame(input, backend);
    CHECK_FALSE(over_arr.ok());
    CHECK(over_arr.cmd_array_values_max_used == 24u);
    REQUIRE(over_arr.guard_usage.count("cmd_array_values") == 1);
    CHECK(over_arr.guard_usage.at("cmd_array_values").used == 24u);
    CHECK(over_arr.guard_usage.at("cmd_array_values").ratio == doctest::Approx(24.0 / 16.0));
}
