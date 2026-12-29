// The cursor calls of one draw combine to one write, and each VM keeps its own.
#include "runtime/interface_engine/ui_cursor_library.h"

#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_piece_check.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/piece_display.h"
#include "../../../../tests/support/interface_engine/recording_backend.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

using caliper_ui::test::PieceDisplay;
using caliper_ui::test::RecordingBackend;

namespace {

struct NestedDraw : caliper_ui::test::Backend {
    caliper_ui::UiVm inner;
    caliper_ui::UiFrameResult result;

    void text(std::string_view, bool, bool) override {
        caliper_ui::UiFrameInput input;
        input.cursor.has_history = true;
        input.cursor.steps = {40, 50};
        caliper_ui::test::Backend backend;
        result = inner.frame(input, backend);
    }
};

}  // namespace

TEST_CASE("two VMs on one thread keep separate cursor writes during a nested draw") {
    NestedDraw nested;
    REQUIRE(nested.inner.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    cursor.set(50)
end }
)luau"));
    caliper_ui::UiVm outer;
    REQUIRE(outer.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    cursor.set(10)
    ui.text("draw the inner piece")
    if cursor.get().step ~= 10 then error("outer cursor changed") end
    cursor.step(1)
end }
)luau"));

    caliper_ui::UiFrameInput input;
    input.cursor.has_history = true;
    input.cursor.steps = {10, 20};
    const auto result = outer.frame(input, nested);
    REQUIRE(result.ok());
    REQUIRE(nested.result.ok());
    REQUIRE(nested.result.cursor_writes.size() == 1);
    CHECK(nested.result.cursor_writes.front().step == 50);
    REQUIRE(result.cursor_writes.size() == 1);
    CHECK(result.cursor_writes.front().step == 20);
}

TEST_CASE("ui_piece: cursor module exposes read-only CursorInfo, strict typing, intra-frame updates, and viewer_only writes") {
    SUBCASE("cursor.get returns read-only CursorInfo with steps capped at kResourceElementsMax") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local c: CursorInfo = cursor.get()
        if not table.isfrozen(c) or not table.isfrozen(c.steps) then
            error("CursorInfo and steps must be readonly")
        end
        if not table.isfrozen(cursor) then
            error("cursor module table must be readonly")
        end
        state.set("snap", {
            c.step,
            c.first,
            c.latest,
            c.live and 1 or 0,
            c.playing and 1 or 0,
            c.speed,
            c.has_history and 1 or 0,
            #c.steps,
            c.steps[1],
            c.steps[#c.steps],
        })
    end,
}
)luau";
        caliper_ui::UiVm vm;
        caliper_ui::UiFrameLimits lim;
        lim.max_resource_elements = 4096;
        REQUIRE_MESSAGE(vm.load(src, lim), vm.diagnostic().code << ": " << vm.diagnostic().message);

        caliper_ui::UiFrameInput in;
        in.cursor.step = 4200;
        in.cursor.first = 1;
        in.cursor.latest = 5000;
        in.cursor.live = false;
        in.cursor.playing = true;
        in.cursor.speed = 25.0;
        in.cursor.has_history = true;
        in.cursor.steps.reserve(5000);
        for (std::int64_t s = 1; s <= 5000; ++s)
            in.cursor.steps.push_back(s);

        RecordingBackend backend;
        const caliper_ui::UiFrameResult res = vm.frame(in, backend);
        REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
        REQUIRE(res.state_writes.size() == 1);
        const auto& arr = res.state_writes[0].value;
        REQUIRE(arr.size() == 10);
        CHECK(arr[0].get<double>() == 4200.0);
        CHECK(arr[1].get<double>() == 1.0);
        CHECK(arr[2].get<double>() == 5000.0);
        CHECK(arr[3].get<double>() == 0.0);
        CHECK(arr[4].get<double>() == 1.0);
        CHECK(arr[5].get<double>() == 25.0);
        CHECK(arr[6].get<double>() == 1.0);
        CHECK(arr[7].get<double>() == 4096.0);
        // Keeps the newest max_resource_elements entries (5000 - 4096 + 1 = 905 .. 5000).
        CHECK(arr[8].get<double>() == static_cast<double>(5000 - 4096 + 1));
        CHECK(arr[9].get<double>() == 5000.0);
    }

    SUBCASE("--!strict static checking accepts valid cursor overloads and rejects bad types and unknown keys") {
        const std::string good_src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local c: CursorInfo = cursor.get()
        local _s: number = c.step
        local _h: boolean = c.has_history
        local _arr: { number } = c.steps
        cursor.set(20)
        local opts: CursorSetOpts = { step = 20, live = false, playing = false, speed = 5.0 }
        cursor.set(opts)
        cursor.set({ live = true })
        cursor.step(-1)
        cursor.follow()
    end,
}
)luau";
        const caliper_ui::UiCheckResult ok = caliper_ui::check_and_compile_ui_piece(good_src);
        CHECK_MESSAGE(ok.ok(), ok.diagnostic.code << ": " << ok.diagnostic.message);

        const char* bad_type_sources[] = {
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        cursor.set(\"bad\")\n    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        cursor.set({ step = \"bad\" })\n    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        cursor.set({ live = 1 })\n    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        local _bad = cursor.get().bogus\n    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        cursor.step(\"bad\")\n    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        cursor.follow(1)\n    end,\n}\n",
        };
        for (const char* bad_src : bad_type_sources) {
            const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(bad_src);
            const std::string src_str(bad_src);
            CAPTURE(src_str);
            CHECK_FALSE(res.ok());
            CHECK(res.diagnostic.code == caliper_codes::kPieceUiTypeError);
        }

        const char* bad_runtime_sources[] = {
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        cursor.set(0 / 0)\n    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        cursor.set(math.huge)\n    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        cursor.set({ speed = 0 })\n    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        cursor.set({ speed = -2 })\n    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        cursor.set({ step = 0 / 0 })\n    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        cursor.set({ bogus = 1 })\n    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        cursor.step(0 / 0)\n    end,\n}\n",
            "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        (cursor :: any).get = nil\n    end,\n}\n",
        };
        for (const char* bad_src : bad_runtime_sources) {
            caliper_ui::UiVm vm;
            REQUIRE_MESSAGE(vm.load(bad_src), vm.diagnostic().code << ": " << vm.diagnostic().message);
            RecordingBackend backend;
            caliper_ui::UiFrameInput in;
            const caliper_ui::UiFrameResult res = vm.frame(in, backend);
            const std::string src_str(bad_src);
            CAPTURE(src_str);
            CHECK_FALSE(res.ok());
            CHECK(res.error.code == caliper_codes::kProgramUiError);
        }
    }

    SUBCASE("intra-frame consistency updates cursor.get immediately and works in viewer_only mode") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local c0 = cursor.get()
        cursor.set(22)
        local c1 = cursor.get()
        cursor.step(-1)
        local c2 = cursor.get()
        cursor.set({ step = 30, playing = true, speed = 25 })
        local c3 = cursor.get()
        cursor.follow()
        local c4 = cursor.get()
        cursor.step(0) -- no-op: should not enqueue a write
        state.set("trace", {
            c0.step, c0.live and 1 or 0,
            c1.step, c1.live and 1 or 0, c1.playing and 1 or 0,
            c2.step, c2.live and 1 or 0,
            c3.step, c3.live and 1 or 0, c3.playing and 1 or 0, c3.speed,
            c4.step, c4.live and 1 or 0, c4.playing and 1 or 0,
        })
    end,
}
)luau";
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);

        for (bool viewer_only : {false, true}) {
            CAPTURE(viewer_only);
            caliper_ui::UiFrameInput in;
            in.viewer_only = viewer_only;
            in.cursor.step = 40;
            in.cursor.first = 10;
            in.cursor.latest = 40;
            in.cursor.live = true;
            in.cursor.playing = false;
            in.cursor.speed = 10.0;
            in.cursor.has_history = true;
            in.cursor.steps = {10, 20, 30, 40};

            RecordingBackend backend;
            const caliper_ui::UiFrameResult res = vm.frame(in, backend);
            REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
            REQUIRE(res.state_writes.size() == 1);
            const auto& t = res.state_writes[0].value;
            REQUIRE(t.size() == 14);
            // c0: live at 40
            CHECK(t[0].get<double>() == 40.0);
            CHECK(t[1].get<double>() == 1.0);
            // c1: after cursor.set(22) -> snapped to 20, held, not playing
            CHECK(t[2].get<double>() == 20.0);
            CHECK(t[3].get<double>() == 0.0);
            CHECK(t[4].get<double>() == 0.0);
            // c2: after cursor.step(-1) -> 10, held
            CHECK(t[5].get<double>() == 10.0);
            CHECK(t[6].get<double>() == 0.0);
            // c3: after cursor.set({ step = 30, playing = true, speed = 25 })
            CHECK(t[7].get<double>() == 30.0);
            CHECK(t[8].get<double>() == 0.0);
            CHECK(t[9].get<double>() == 1.0);
            CHECK(t[10].get<double>() == 25.0);
            // c4: after cursor.follow() -> live at 40, not playing
            CHECK(t[11].get<double>() == 40.0);
            CHECK(t[12].get<double>() == 1.0);
            CHECK(t[13].get<double>() == 0.0);

            // Multiple cursor.* writes in one frame coalesce into a single effective write.
            REQUIRE(res.cursor_writes.size() == 1);
            CHECK(res.cursor_writes[0].kind == caliper_ui::UiCursorWrite::Kind::set);
            CHECK_FALSE(res.cursor_writes[0].step.has_value());
            CHECK(res.cursor_writes[0].live == std::optional<bool>{true});
            CHECK(res.cursor_writes[0].playing == std::optional<bool>{false});
            CHECK(res.cursor_writes[0].speed == std::optional<double>{25.0});
        }

        // Verify UiPanelHost::draw forwards coalesced cursor_writes as well.
        PieceDisplay ui;
        const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
        caliper_ui::UiPanelHost host;
        host.set_piece("prog_cursor", "sha256:cursor_fwd", src);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(400.0f, 300.0f));
        ImGui::Begin("Cursor Host");
        caliper_ui::UiFrameInput in;
        in.viewer_only = true;
        in.cursor.step = 40;
        in.cursor.first = 10;
        in.cursor.latest = 40;
        in.cursor.live = true;
        in.cursor.has_history = true;
        in.cursor.steps = {10, 20, 30, 40};
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(10.0f, 30.0f), ImVec2(390.0f, 290.0f), in, look);
        ImGui::End();
        ui.end_frame();
        REQUIRE_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
        CHECK(out.cursor_writes.size() == 1);
    }

    SUBCASE("cursor writes do not consume kCommandsPerFrameMax and coalesce 1000 loop calls") {
        // (a) cursor.set / cursor.step / cursor.follow + kCommandsPerFrameMax cmd.run calls in the same frame succeed.
        {
            const std::string src =
                "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n"
                "        cursor.set(10)\n        cursor.step(1)\n"
                "        cursor.set({ playing = true, speed = 20 })\n        cursor.follow()\n"
                "        for i = 1, " +
                std::to_string(caliper_ui::limits::kCommandsPerFrameMax) +
                " do\n            cmd.run(\"session.ping\", { idx = i })\n        end\n    end,\n}\n";
            caliper_ui::UiVm vm;
            REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);

            caliper_ui::UiFrameInput in;
            in.viewer_only = false;
            in.cursor.step = 40;
            in.cursor.first = 10;
            in.cursor.latest = 40;
            in.cursor.live = true;
            in.cursor.has_history = true;
            in.cursor.steps = {10, 20, 30, 40};

            RecordingBackend backend;
            const caliper_ui::UiFrameResult res = vm.frame(in, backend);
            REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
            CHECK(res.commands.size() == caliper_ui::limits::kCommandsPerFrameMax);
            REQUIRE(res.cursor_writes.size() == 1);
            CHECK(res.cursor_writes[0].live == std::optional<bool>{true});
            CHECK(res.cursor_writes[0].playing == std::optional<bool>{false});
            CHECK(res.cursor_writes[0].speed == std::optional<double>{20.0});
        }

        // (b) 1,000 cursor.set calls in one frame coalesce to O(1) host storage and land on final step.
        {
            const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        for i = 1, 999 do
            cursor.set(10 + ((i % 4) * 10))
        end
        cursor.set(20)
        local final_cur = cursor.get()
        state.set("final_step", final_cur.step)
        state.set("final_live", final_cur.live)
    end,
}
)luau";
            caliper_ui::UiVm vm;
            REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);

            caliper_ui::UiFrameInput in;
            in.cursor.step = 40;
            in.cursor.first = 10;
            in.cursor.latest = 40;
            in.cursor.live = true;
            in.cursor.has_history = true;
            in.cursor.steps = {10, 20, 30, 40};

            RecordingBackend backend;
            const caliper_ui::UiFrameResult res = vm.frame(in, backend);
            REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
            CHECK(res.peak_memory_bytes < caliper_ui::limits::kMemoryBytesMax);
            REQUIRE(res.cursor_writes.size() == 1);
            CHECK(res.cursor_writes[0].kind == caliper_ui::UiCursorWrite::Kind::set);
            CHECK(res.cursor_writes[0].step == std::optional<std::int64_t>{20});
            CHECK(res.cursor_writes[0].live == std::optional<bool>{false});
            CHECK(res.cursor_writes[0].playing == std::optional<bool>{false});
            REQUIRE(res.state_writes.size() == 2);
            CHECK(res.state_writes[0].value.get<double>() == 20.0);
            CHECK(res.state_writes[1].value.get<bool>() == false);
        }

        // (c) Empty history ignores hold/step mutations without detaching live.
        {
            const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        cursor.set(10)
        cursor.step(-1)
        cursor.set({ playing = true })
        local cur = cursor.get()
        state.set("empty_live", cur.live)
        state.set("empty_playing", cur.playing)
        state.set("empty_step", cur.step)
    end,
}
)luau";
            caliper_ui::UiVm vm;
            REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);

            caliper_ui::UiFrameInput in;
            in.cursor.step = 0;
            in.cursor.first = 0;
            in.cursor.latest = 0;
            in.cursor.live = true;
            in.cursor.playing = false;
            in.cursor.has_history = false;
            in.cursor.steps = {};

            RecordingBackend backend;
            const caliper_ui::UiFrameResult res = vm.frame(in, backend);
            REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
            CHECK(res.cursor_writes.empty());
            REQUIRE(res.state_writes.size() == 3);
            CHECK(res.state_writes[0].value.get<bool>() == true);
            CHECK(res.state_writes[1].value.get<bool>() == false);
            CHECK(res.state_writes[2].value.get<double>() == 0.0);
        }
    }
}
