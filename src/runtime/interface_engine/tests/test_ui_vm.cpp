// The VM stops a piece at its limits and gives each frame only its own work.
#include "runtime/interface_engine/ui_vm.h"

#include "runtime/interface_engine/ui_limits.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <Luau/Common.h>
#include <doctest/doctest.h>
#include <lua.h>
#include <lualib.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

LUAU_DYNAMIC_FASTFLAG(LuauGcHeapShrinkFix)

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
