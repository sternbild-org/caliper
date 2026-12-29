// The commands of a draw keep their budget, their viewer rule and their bytes.
#include "runtime/interface_engine/ui_cmd_library.h"

#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/recording_backend.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

using caliper_ui::test::RecordingBackend;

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

TEST_CASE("ui_piece: cmd.run queues commands, enforces caps and validation, and suppresses in viewer mode") {
    const std::string run_src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        cmd.run("run.pause", { op = "pause" })
        cmd.run("run.set_param", { name = "lr", value = 0.001 })
        ui.text("cmd ok")
    end,
}
)luau";

    SUBCASE("interactive mode populates outbound commands with exact names and JSON args") {
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(run_src), vm.diagnostic().code << ": " << vm.diagnostic().message);
        RecordingBackend backend;
        caliper_ui::UiFrameInput input;
        input.viewer_only = false;
        const caliper_ui::UiFrameResult res = vm.frame(input, backend);
        REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
        REQUIRE(res.commands.size() == 2);
        CHECK(res.commands_queued == 2);
        CHECK(res.commands[0].name == "run.pause");
        CHECK(res.commands[0].args == nlohmann::json::object({{"op", "pause"}}));
        CHECK(res.commands[1].name == "run.set_param");
        CHECK(res.commands[1].args["name"] == "lr");
        CHECK(res.commands[1].args["value"].get<double>() == doctest::Approx(0.001));
    }

    SUBCASE("viewer_only mode suppresses outbound commands completely") {
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(run_src), vm.diagnostic().code << ": " << vm.diagnostic().message);
        RecordingBackend backend;
        caliper_ui::UiFrameInput input;
        input.viewer_only = true;
        const caliper_ui::UiFrameResult res = vm.frame(input, backend);
        REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
        CHECK(res.commands.empty());
        CHECK(res.commands_queued == 0);
        // The host of a page can take one command itself.
        input.page_command = "run.set_param";
        const caliper_ui::UiFrameResult taken = vm.frame(input, backend);
        REQUIRE_MESSAGE(taken.ok(), taken.error.code << ": " << taken.error.message);
        REQUIRE(taken.commands.size() == 1);
        CHECK(taken.commands[0].name == "run.set_param");
        CHECK(taken.commands_queued == 1);
    }

    SUBCASE("exceeding kCommandsPerFrameMax commands in one frame trips program.ui_over_limits") {
        const std::string over_src =
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n"
            "        for _i = 1, " +
            std::to_string(caliper_ui::limits::kCommandsPerFrameMax + 1) +
            " do\n            cmd.run(\"run.pause\", { op = \"pause\" })\n        end\n    end,\n}\n";
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(over_src), vm.diagnostic().code << ": " << vm.diagnostic().message);
        RecordingBackend backend;
        caliper_ui::UiFrameInput input;
        input.viewer_only = false;
        const caliper_ui::UiFrameResult res = vm.frame(input, backend);
        CHECK_FALSE(res.ok());
        CHECK(res.error.code == caliper_codes::kProgramUiOverLimits);
    }

    SUBCASE("invalid command names and non-serializable args trip program.ui_error") {
        const char* bad_sources[] = {
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        cmd.run(\"bad\", {})\n    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        cmd.run(\"\", {})\n    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        cmd.run(\"run.pause\", { fn = function() end })\n    end,\n}\n",
        };
        for (const char* bad_src : bad_sources) {
            caliper_ui::UiVm vm;
            REQUIRE_MESSAGE(vm.load(bad_src), vm.diagnostic().code << ": " << vm.diagnostic().message);
            RecordingBackend backend;
            caliper_ui::UiFrameInput input;
            input.viewer_only = false;
            const caliper_ui::UiFrameResult res = vm.frame(input, backend);
            CHECK_FALSE(res.ok());
            CHECK(res.error.code == caliper_codes::kProgramUiError);
        }
    }

    SUBCASE("flat 1-D numeric arrays up to 16384 succeed and larger or non-numeric containers fail") {
        const std::string mnist_src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local pixels: { number } = table.create(784, 0)
        for i = 1, 784 do
            pixels[i] = (i - 1) / 784.0
        end
        cmd.run("run.eval", { shape = { 1, 1, 28, 28 }, values = pixels })
    end,
}
)luau";
        {
            caliper_ui::UiVm vm;
            REQUIRE_MESSAGE(vm.load(mnist_src), vm.diagnostic().code << ": " << vm.diagnostic().message);
            RecordingBackend backend;
            caliper_ui::UiFrameInput input;
            input.viewer_only = false;
            const caliper_ui::UiFrameResult res = vm.frame(input, backend);
            REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
            REQUIRE(res.commands.size() == 1);
            CHECK(res.commands[0].name == "run.eval");
            CHECK(res.commands[0].args["shape"] == nlohmann::json::array({1, 1, 28, 28}));
            REQUIRE(res.commands[0].args["values"].is_array());
            REQUIRE(res.commands[0].args["values"].size() == 784);
            CHECK(res.commands[0].args["values"][0].get<double>() == doctest::Approx(0.0));
            CHECK(res.commands[0].args["values"][783].get<double>() == doctest::Approx(783.0 / 784.0));
        }

        const std::string max_src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local pixels: { number } = table.create(16384, 0.25)
        pixels[1] = 0.0
        pixels[16384] = 1.0
        cmd.run("run.eval", { shape = { 1, 1, 128, 128 }, values = pixels })
    end,
}
)luau";
        {
            caliper_ui::UiVm vm;
            REQUIRE_MESSAGE(vm.load(max_src), vm.diagnostic().code << ": " << vm.diagnostic().message);
            RecordingBackend backend;
            caliper_ui::UiFrameInput input;
            input.viewer_only = false;
            const caliper_ui::UiFrameResult res = vm.frame(input, backend);
            REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
            REQUIRE(res.commands.size() == 1);
            CHECK(res.commands[0].args["shape"] == nlohmann::json::array({1, 1, 128, 128}));
            REQUIRE(res.commands[0].args["values"].size() == 16384);
            CHECK(res.commands[0].args["values"][0].get<double>() == doctest::Approx(0.0));
            CHECK(res.commands[0].args["values"][16383].get<double>() == doctest::Approx(1.0));
        }

        const char* rejected_sources[] = {
            // 16,385 numeric elements exceed kCmdArrayValuesMax (16,384).
            R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local pixels: { number } = table.create(16385, 0.5)
        cmd.run("run.eval", { values = pixels })
    end,
}
)luau",
            // Two large numeric arrays in one cmd.run exceed the 16,640 total scalar cap.
            R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local a: { number } = table.create(10000, 0.5)
        local b: { number } = table.create(10000, 0.5)
        cmd.run("run.eval", { a = a, b = b })
    end,
}
)luau",
            // 257-key string dictionary still exceeds kCmdArgsMaxContainerEntries (256).
            R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local dict: { [string]: number } = {}
        for i = 1, 257 do
            dict["k" .. tostring(i)] = i
        end
        cmd.run("run.eval", dict)
    end,
}
)luau",
            // 257-element non-numeric array still exceeds kCmdArgsMaxContainerEntries (256).
            R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local labels: { string } = table.create(257, "x")
        cmd.run("run.eval", { labels = labels })
    end,
}
)luau",
        };
        for (const char* bad_src : rejected_sources) {
            caliper_ui::UiVm vm;
            caliper_ui::UiFrameLimits cap_lim;
            cap_lim.max_cmd_array_values = 16384;
            REQUIRE_MESSAGE(vm.load(bad_src, cap_lim), vm.diagnostic().code << ": " << vm.diagnostic().message);
            RecordingBackend backend;
            caliper_ui::UiFrameInput input;
            input.viewer_only = false;
            const caliper_ui::UiFrameResult res = vm.frame(input, backend);
            CHECK_FALSE(res.ok());
            CHECK(res.error.code == (bad_src == rejected_sources[0] || bad_src == rejected_sources[1]
                ? caliper_codes::kProgramUiOverLimits : caliper_codes::kProgramUiError));
        }
    }
}
