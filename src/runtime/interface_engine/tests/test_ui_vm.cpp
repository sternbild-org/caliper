// The VM stops a piece at its limits and gives each frame only its own work.
#include "runtime/interface_engine/ui_vm.h"

#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_limits.h"
#include "../../../../tests/support/interface_engine/recording_backend.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <Luau/Common.h>
#include <doctest/doctest.h>
#include <lua.h>
#include <lualib.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <future>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

LUAU_DYNAMIC_FASTFLAG(LuauGcHeapShrinkFix)

using caliper_ui::test::RecordingBackend;

TEST_CASE("the VM discards reads and commands after a frame exceeds its budget") {
    caliper_ui::UiVm vm;
    caliper_ui::UiFrameLimits limits;
    limits.max_commands = 1;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    if params.get("extra") ~= nil then
        params.get("old")
        picks.version("old")
        sources.series("old")
        cmd.run("run.stop")
    end
    cmd.run("run.pause")
end }
)luau", limits));
    caliper_ui::test::Backend backend;
    caliper_ui::UiFrameInput input;
    input.params["extra"] = 1;
    REQUIRE_FALSE(vm.frame(input, backend).ok());
    REQUIRE(vm.collect_garbage_and_recover());

    input.params.clear();
    const auto result = vm.frame(input, backend);
    REQUIRE(result.ok());
    CHECK(result.param_reads.count("extra") == 1);
    CHECK(result.param_reads.count("old") == 0);
    CHECK(result.key_space_reads.empty());
    CHECK(result.missing_sources.empty());
    REQUIRE(result.commands.size() == 1);
    CHECK(result.commands.front().name == "run.pause");
}

TEST_CASE("ui_piece: UiVm enables LuauGcHeapShrinkFix before VM creation") {
    struct NoopUiBackend final : caliper_ui::UiBackend {
        void text(std::string_view, bool, bool) override {}
        bool button(std::string_view, float, float) override { return false; }
        std::pair<double, bool> slider(std::string_view, double v, double, double) override { return {v, false}; }
        std::pair<bool, bool> checkbox(std::string_view, bool v) override { return {v, false}; }
        bool plot_begin(std::string_view, const caliper_ui::UiPlotOptions&) override { return false; }
        void plot_line(std::string_view, const double*, const double*, std::size_t) override {}
        void plot_finish() override {}
    };

    SUBCASE("UiVm full GC shrink and post-shrink frames") {
        // Drives the pinned Luau 0.748 Conformance.test.cpp:3509-3542 table counts
        // through UiVm::frame and UiVm::collect_garbage under default UiFrameLimits{}.
        const std::string src = R"luau(
--!strict
local persistent: { { number } } = {}
local scratch: { { number } } = {}
return {
    draw = function(ctx: UiContext): ()
        if ctx.frame == 1 then
            for i = 1, 10000 do
                persistent[i] = { i }
            end
        elseif ctx.frame >= 2 and ctx.frame <= 6 then
            local offset = (ctx.frame - 2) * 20000
            for i = 1, 20000 do
                scratch[offset + i] = { i }
            end
        elseif ctx.frame == 7 then
            scratch = {}
        else
            local transient: { { number } } = {}
            for i = 1, 1000 do
                transient[i] = { i }
            end
        end
        ui.text("Frame " .. tostring(ctx.frame))
    end,
}
)luau";

        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
        CHECK(DFFlag::LuauGcHeapShrinkFix.value);

        NoopUiBackend backend;
        caliper_ui::UiFrameInput in;

        in.frame = 1;
        const auto f1 = vm.frame(in, backend);
        REQUIRE_MESSAGE(f1.ok(), f1.error.code << ": " << f1.error.message);
        const std::size_t baseline_bytes = vm.current_memory_bytes();

        for (std::uint64_t frame = 2; frame <= 7; ++frame) {
            CAPTURE(frame);
            in.frame = frame;
            const auto res = vm.frame(in, backend);
            REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
            REQUIRE_MESSAGE(vm.diagnostic().ok(), vm.diagnostic().code << ": " << vm.diagnostic().message);
        }

        const std::size_t pre_full_gc_bytes = vm.current_memory_bytes();
        CHECK(pre_full_gc_bytes > baseline_bytes);

        const std::size_t live_after_full_gc = vm.collect_garbage();
        CHECK(live_after_full_gc > 0);
        CHECK_MESSAGE(vm.diagnostic().ok(), vm.diagnostic().code << ": " << vm.diagnostic().message);

        const std::size_t post_full_gc_bytes = vm.current_memory_bytes();
        CHECK(post_full_gc_bytes < pre_full_gc_bytes);

        // Each completed frame exercises allocations after the full collection.
        constexpr std::uint64_t kFirstPostShrinkFrame = 8;
        const std::uint64_t last_post_shrink_frame =
            kFirstPostShrinkFrame + static_cast<std::uint64_t>(caliper_ui::limits::kLintHeapSampleFrames) - 1;
        for (std::uint64_t frame = kFirstPostShrinkFrame; frame <= last_post_shrink_frame; ++frame) {
            CAPTURE(frame);
            in.frame = frame;
            const auto res = vm.frame(in, backend);
            CHECK_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
            CHECK_MESSAGE(vm.diagnostic().ok(), vm.diagnostic().code << ": " << vm.diagnostic().message);
        }
    }

    SUBCASE("upstream ApiAllocationRateAfterFullGC allocation-rate property") {
        // Trigger UiVm::load so DFFlag::LuauGcHeapShrinkFix activation depends solely on UiVm.
        const std::string minimal_src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        ui.text("ok")
    end,
}
)luau";

        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(minimal_src), vm.diagnostic().code << ": " << vm.diagnostic().message);
        CHECK(DFFlag::LuauGcHeapShrinkFix.value);

        // Published upstream Luau 0.748 Conformance.test.cpp:3505-3545 procedure.
        std::unique_ptr<lua_State, void (*)(lua_State*)> state(luaL_newstate(), lua_close);
        lua_State* L = state.get();
        REQUIRE(L != nullptr);

        lua_createtable(L, 0, 0);
        for (int i = 1; i <= 10000; ++i) {
            lua_createtable(L, 1, 0);
            lua_rawseti(L, -2, i);
        }

        lua_createtable(L, 0, 0);
        for (int i = 1; i <= 100000; ++i) {
            lua_createtable(L, 1, 0);
            lua_rawseti(L, -2, i);
        }
        lua_pop(L, 1);

        lua_gc(L, LUA_GCCOLLECT, 0);

        // Luau 0.748 VM/src/lgc.cpp returns -1 until the first rate is available.
        std::int64_t idle_rate;
        while ((idle_rate = lua_allocationrate(L)) == -1) std::this_thread::yield();
        CHECK(idle_rate == 0);

        lua_createtable(L, 0, 0);
        for (int i = 1; i <= 1000; ++i) {
            lua_createtable(L, 1, 0);
            lua_rawseti(L, -2, i);
        }

        const std::int64_t active_rate = lua_allocationrate(L);
        CHECK(active_rate > 0);
        CHECK(active_rate < std::numeric_limits<std::int64_t>::max());
    }
}

TEST_CASE("ui_piece: UiVm records state_reads, param_reads, and key_space_reads per frame") {
    caliper_ui::UiVm vm;
    const char* kReadSrc = R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    local step_mode = state.get("mode")
    if step_mode == "specific" then
        local _a = state.get("present_key")
        local _b = state.get("missing_key")
        local _p = params.get("gain")
        local _pm = params.get("missing_param")
        local _s = picks.selection("items")
        local _c = picks.count("cloud")
        local _v = picks.version("ver_space")
    else
        local _any = picks.selection()
    end
    ui.text("Reads")
end }
)luau";
    REQUIRE_MESSAGE(vm.load(kReadSrc), vm.diagnostic().message);

    struct NullBackend final : caliper_ui::UiBackend {
        void text(std::string_view, bool, bool) override {}
        bool button(std::string_view, float, float) override { return false; }
        std::pair<double, bool> slider(std::string_view, double v, double, double) override { return {v, false}; }
        std::pair<bool, bool> checkbox(std::string_view, bool v) override { return {v, false}; }
        bool plot_begin(std::string_view, const caliper_ui::UiPlotOptions&) override { return true; }
        void plot_line(std::string_view, const double*, const double*, std::size_t) override {}
        void plot_finish() override {}
    } backend;

    caliper_ui::UiFrameInput input;
    input.states = {{"mode", "specific"}, {"present_key", 42}, {"unread_key", 99}};
    input.params = {{"gain", 1.5}, {"unread_param", 2.0}};
    const auto res1 = vm.frame(input, backend);
    REQUIRE_MESSAGE(res1.ok(), res1.error.message);
    CHECK(res1.state_reads.count("mode") == 1);
    CHECK(res1.state_reads.count("present_key") == 1);
    CHECK(res1.state_reads.count("missing_key") == 1);
    CHECK(res1.state_reads.count("unread_key") == 0);
    CHECK(res1.param_reads.count("gain") == 1);
    CHECK(res1.param_reads.count("missing_param") == 1);
    CHECK(res1.param_reads.count("unread_param") == 0);
    CHECK(res1.key_space_reads.count("items") == 1);
    CHECK(res1.key_space_reads.count("cloud") == 1);
    CHECK(res1.key_space_reads.count("ver_space") == 1);
    CHECK(res1.key_space_reads.count("") == 0);
    // Node overhead for 8 unique std::set entries (3 state + 2 param + 3 key_space) is included in frame_host_bytes.
    CHECK(res1.frame_host_bytes >= 8u * (sizeof(std::string) + 4u * sizeof(void*)));

    // Next frame resets read sets and records wildcard selection read.
    input.states["mode"] = "wildcard";
    const auto res2 = vm.frame(input, backend);
    REQUIRE_MESSAGE(res2.ok(), res2.error.message);
    CHECK(res2.state_reads == std::set<std::string>{"mode"});
    CHECK(res2.param_reads.empty());
    CHECK(res2.key_space_reads == std::set<std::string>{""});

    // Reload closes the VM cleanly (F7) and starts with empty read sets.
    REQUIRE_MESSAGE(vm.load(R"luau(
--!strict
return { draw = function(_ctx: UiContext): ()
    ui.text("Reloaded")
end }
)luau"), vm.diagnostic().message);
    const auto res3 = vm.frame(input, backend);
    REQUIRE_MESSAGE(res3.ok(), res3.error.message);
    CHECK(res3.state_reads.empty());
    CHECK(res3.param_reads.empty());
    CHECK(res3.key_space_reads.empty());
}

TEST_CASE("ui_piece: per-frame count guards") {
    SUBCASE("command cap stops with program.ui_over_limits") {
        RecordingBackend backend;
        caliper_ui::UiFrameInput input;
        const std::string cmd_src = R"luau(
return {
    draw = function(ctx: UiContext): ()
        state.set("a", 1)
        state.set("b", 2)
        state.set("c", 3)
    end,
}
)luau";
        caliper_ui::UiVm vm_cmd;
        caliper_ui::UiFrameLimits lim_cmd;
        lim_cmd.max_commands = 2;
        REQUIRE(vm_cmd.load(cmd_src, lim_cmd));
        const caliper_ui::UiFrameResult r_cmd = vm_cmd.frame(input, backend);
        CHECK_FALSE(r_cmd.ok());
        CHECK(r_cmd.error.code == caliper_codes::kProgramUiOverLimits);
    }

    SUBCASE("missing draw export fails load with program.ui_error") {
        const std::string src = "return { not_draw = 1 }\n";
        caliper_ui::UiVm vm;
        CHECK_FALSE(vm.load(src));
        CHECK_FALSE(vm.ready());
        CHECK(vm.diagnostic().code == caliper_codes::kProgramUiError);
    }
}

TEST_CASE("ui_piece: memory cap triggers program.ui_over_memory with zero leaked bytes") {
    const std::string src = R"luau(
return {
    draw = function(ctx: UiContext): ()
        local t: { string } = {}
        while true do
            t[#t + 1] = string.rep("x", 65536)
        end
    end,
}
)luau";

    caliper_ui::UiVm vm;
    caliper_ui::UiFrameLimits lim;

    REQUIRE_MESSAGE(vm.load(src, lim), vm.diagnostic().code << ": " << vm.diagnostic().message);
    const std::size_t loaded_heap = vm.current_memory_bytes();
    MESSAGE("Memory cap loaded heap: " << loaded_heap << " bytes");
    // Keep the allocation budget independent of the resident host modules.
    lim.max_memory_bytes = loaded_heap + 2 * 1024 * 1024;
    REQUIRE_MESSAGE(vm.load(src, lim), vm.diagnostic().code << ": " << vm.diagnostic().message);

    RecordingBackend backend;
    caliper_ui::UiFrameInput input;
    const caliper_ui::UiFrameResult res = vm.frame(input, backend);
    CHECK_FALSE(res.ok());
    CHECK(res.error.code == caliper_codes::kProgramUiOverMemory);
    CHECK(vm.peak_memory_bytes() <= lim.max_memory_bytes);

    // Reloading with an invalid source closes the Lua VM first without allocating a new one;
    // budgeted_alloc must account down to exactly 0 bytes.
    CHECK_FALSE(vm.load("--!nocheck\nreturn {}"));
    CHECK(vm.current_memory_bytes() == 0);
}

TEST_CASE("ui_piece: bounded-heap GC reclaims transient source tensors and scratch arrays across frames") {
    const std::string src = R"luau(
--!strict
local live_state: { number } = table.create(131072, 0.25)
local scratch: { number } = {}

return {
    draw = function(ctx: UiContext): ()
        local chunk = sources.tensor("chunk")
        if chunk == nil or #chunk.values ~= 50176 then
            error("expected 50176-element chunk tensor")
        end

        local next_scratch: { number } = {}
        for i = 1, 12544 do
            next_scratch[i] = chunk.values[i] + ctx.frame
        end
        scratch = next_scratch

        local idx = (ctx.frame % 131072) + 1
        live_state[idx] = scratch[1] + chunk.values[50176]
        ui.text(string.format("frame=%d val=%.2f", ctx.frame, live_state[idx]))
    end,
}
)luau";

    caliper_ui::UiVm vm;
    caliper_ui::UiFrameLimits lim;
    lim.max_memory_bytes = caliper_ui::limits::kMemoryBytesMax;

    REQUIRE_MESSAGE(vm.load(src, lim), vm.diagnostic().code << ": " << vm.diagnostic().message);
    CHECK(vm.current_memory_bytes() >= 2 * 1024 * 1024);

    caliper_ui::UiFrameInput input;
    input.width = 480.0f;
    input.height = 360.0f;
    input.dt = 1.0f / 60.0f;
    caliper_ui::UiTensorData chunk;
    chunk.shape = {64, 28, 28};
    chunk.dtype = "f32";
    chunk.values.assign(50176, 0.5);
    input.tensors["chunk"] = std::move(chunk);

    RecordingBackend backend;
    for (int f = 1; f <= 120; ++f) {
        backend.calls.clear();
        input.frame = static_cast<std::uint64_t>(f);
        const caliper_ui::UiFrameResult res = vm.frame(input, backend);
        REQUIRE_MESSAGE(res.ok(), "frame " << f << ": " << res.error.code << ": " << res.error.message);
        CHECK(res.memory_bytes <= caliper_ui::limits::kMemoryBytesMax);
        CHECK(res.peak_memory_bytes <= caliper_ui::limits::kMemoryBytesMax);
        REQUIRE(backend.calls.size() == 1);
    }

    CHECK(vm.peak_memory_bytes() <= caliper_ui::limits::kMemoryBytesMax);
    CHECK(vm.current_memory_bytes() < caliper_ui::limits::kMemoryBytesMax / 2);
    CHECK(vm.current_memory_bytes() >= 2 * 1024 * 1024);

    CHECK_FALSE(vm.load("--!nocheck\nreturn {}"));
    CHECK(vm.current_memory_bytes() == 0);
}

TEST_CASE("ui_piece: ctx.run_state follows the run through each state and is nil without a run") {
    const std::string source = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        ui.text(ctx.run_state or "nil")
    end,
}
)luau";
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(source));

    const auto shown = [&](const std::optional<std::string>& run_state, bool viewer_only) {
        RecordingBackend backend;
        caliper_ui::UiFrameInput input;
        input.width = 200.0f;
        input.height = 100.0f;
        input.viewer_only = viewer_only;
        input.run_state = run_state;
        const caliper_ui::UiFrameResult res = vm.frame(input, backend);
        REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
        REQUIRE(backend.calls.size() == 1);
        return backend.calls[0].label;
    };

    // A run that starts, pauses, resumes, steps, finishes and detaches.
    CHECK(shown(std::nullopt, false) == "nil");
    CHECK(shown("none", false) == "none");
    CHECK(shown("running", false) == "running");
    CHECK(shown("pausing", false) == "pausing");
    CHECK(shown("paused", false) == "paused");
    CHECK(shown("stepping", false) == "stepping");
    CHECK(shown("running", false) == "running");
    CHECK(shown("finished", false) == "finished");
    CHECK(shown(std::nullopt, false) == "nil");
    // The viewer mode of Caliper Web reads the same values.
    CHECK(shown("paused", true) == "paused");
    CHECK(shown(std::nullopt, true) == "nil");
}

// A guard: this test passes without the run state change too. It stops a later change from making the field affect a piece that ignores it.
TEST_CASE("ui_piece: guard, a piece that does not read ctx.run_state is unaffected by it") {
    const std::string source = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        ui.text(string.format("step=%d", ctx.step or 0))
    end,
}
)luau";
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(source));
    for (const std::optional<std::string> run_state : {std::optional<std::string>(), std::optional<std::string>("paused")}) {
        RecordingBackend backend;
        caliper_ui::UiFrameInput input;
        input.width = 200.0f;
        input.height = 100.0f;
        input.step = 5;
        input.run_state = run_state;
        const caliper_ui::UiFrameResult res = vm.frame(input, backend);
        REQUIRE(res.ok());
        REQUIRE(backend.calls.size() == 1);
        CHECK(backend.calls[0].label == "step=5");
    }
}

TEST_CASE("ui_piece: synchronous callers bound module and draw loops") {
    constexpr auto loop = R"luau(
local function loop(): ()
    while true do end
end
)luau";
    caliper_ui::UiVm vm;
    SUBCASE("module load") {
        const std::string source = std::string(loop) + R"luau(
pcall(loop)
return { draw = function(_ctx: UiContext) end }
)luau";
        CHECK_FALSE(vm.load(source));
        CHECK(vm.diagnostic().code == caliper_codes::kProgramUiOverLimits);
    }
    SUBCASE("draw") {
        const std::string source = std::string(loop) + R"luau(
return { draw = function(_ctx: UiContext)
    state.set("uncommitted", true)
    pcall(loop)
end }
)luau";
        REQUIRE_MESSAGE(vm.load(source), vm.diagnostic().message);
        RecordingBackend backend;
        const auto result = vm.frame({}, backend);
        CHECK(result.error.code == caliper_codes::kProgramUiOverLimits);
        CHECK(result.state_writes.empty());
    }
}

TEST_CASE("ui_piece: native Stop reaches a protected comparator and discards writes") {
    constexpr auto source = R"luau(
return { draw = function(_ctx: UiContext)
    state.set("uncommitted", true)
    pcall(function()
        table.sort({3, 1, 2}, function(_a, _b): boolean
            ui.text("Comparator")
            while true do end
            return false
        end)
    end)
    state.set("caught", true)
end }
)luau";
    struct ComparatorBackend final : RecordingBackend {
        std::promise<bool> entered;

        void text(std::string_view, bool, bool) override { entered.set_value(true); }
    } backend;
    std::atomic_bool stop{false};
    auto entered = backend.entered.get_future();
    auto work = std::async(std::launch::async, [&] {
        caliper_ui::UiVm vm{stop};
        if (!vm.load(source)) {
            caliper_ui::UiFrameResult result;
            backend.entered.set_value(false);
            result.error = vm.diagnostic();
            return result;
        }
        return vm.frame({}, backend);
    });

    const bool comparator = entered.get();
    stop.store(true);
    const auto result = work.get();
    REQUIRE_MESSAGE(comparator, result.error.message);
    CHECK(result.error.code == caliper_codes::kProgramUiError);
    CHECK(result.error.message == "UI piece stopped.");
    CHECK(result.state_writes.empty());
    CHECK(result.commands.empty());
}
