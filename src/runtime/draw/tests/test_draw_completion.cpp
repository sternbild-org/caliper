// Draw Pace and Completion

#include "compute/gfx/gfx.h"
#include "compute/programs/piece.h"
#include "compute/programs/pieces.h"
#include "compute/programs/sandbox.h"
#include "runtime/draw/draw_runtime.h"
#include "runtime/draw/draw_runtime_impl.h"
#include "support/gfx/draw_runtime_fixtures.h"
#include "support/gfx/example_pieces.h"

#include <doctest/doctest.h>

#include <cstdio>
#include <string>
#include <vector>

namespace cd = caliper_draw;
namespace cp = caliper_builder::programs;
namespace cs = caliper_builder::blueprint;
namespace ex = caliper_test_pieces;
namespace gfx = caliper_gfx;

using caliper_test_draw_runtime::Host;
using caliper_test_draw_runtime::checks;
using caliper_test_draw_runtime::frame;
using caliper_test_draw_runtime::give_arcs;
using caliper_test_draw_runtime::timed_caps;
using caliper_test_draw_runtime::version;

namespace {

// The words of the hang guard in a stop message, from the constant.
std::string guard_text() {
    char b[48];
    std::snprintf(b, sizeof b, "did not finish in %g s", cd::kHangGuardMs / 1000.0);
    return b;
}

// The rules of time in draw_runtime.cpp, whose constants are private to it.
constexpr int kWindowFrames = 30;       // kWindowFrames: frames in a row over draw.frame_ms before a warning
constexpr double kLateMs = 1000.0;      // kTimeoutMs: a frame that is not done after this time is late
constexpr int kLateFrames = 3;          // kLateFrames: late frames in a row before a warning

}  // namespace

TEST_CASE("a program over its frame time for 30 frames warns, naming its costliest pass, keeps drawing, and clears under budget") {
    Host h;
    cd::DrawRuntime rt(h.gfx, true, checks());
    cd::Instance in;
    in.program = "tower_arcs";
    cs::Piece arcs = ex::ring_arcs();
    arcs.draw->frame_ms = 4.0;   // a stated draw.frame_ms: without one there is no such warning
    REQUIRE(rt.install(arcs, in, 1).ok());
    give_arcs(rt, ex::arc_resources(), 1);
    CHECK(rt.status().frame_limit_ms == arcs.draw->frame_ms);

    // A spike, and 29 slow frames then a fast one, never warn.
    for (int i = 0; i < kWindowFrames - 1; ++i) {
        REQUIRE(frame(h, rt).size() == 1);
        rt.frame_done(9.0);
    }
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_done(1.0);
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().warning.ok());
    for (int i = 0; i < kWindowFrames; ++i) {
        REQUIRE(frame(h, rt).size() == 1);
        rt.frame_done(20.0);
    }
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().frame_ms == 20.0);
    CHECK(rt.status().warning.ok());
    // The next frame measures each pass in a submit of its own.
    const std::vector<gfx::Frame> measured = frame(h, rt);
    REQUIRE(measured.size() == 3);
    rt.frame_done(1.0);
    rt.frame_done(1.5);
    CHECK(rt.status().state == cd::DrawState::running);
    rt.frame_done(50.0);
    const cd::DrawStatus s = rt.status();
    CHECK(s.state == cd::DrawState::running);
    CHECK(s.error.ok());
    CHECK(s.warning.code == cp::kProgramDrawOverTime);
    CHECK(s.warning.where == "draw.passes[2]");
    CHECK(s.pass == 2);
    CHECK(s.entry == "bloom");
    CHECK(s.warning.message == "tower_arcs: draw pass 2 (bloom) took 50.0 ms a frame, above its 4 ms");
    // The program keeps its objects and keeps drawing; a fast frame clears the warning.
    CHECK(!rt.internals().passes.empty());
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_done(18.0);
    CHECK(rt.status().warning.code == cp::kProgramDrawOverTime);
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_done(2.0);
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().warning.ok());
    CHECK(rt.status().pass == -1);
    CHECK(rt.status().entry.empty());
}

TEST_CASE("a measured frame back under the limit records no warning") {
    Host h;
    cd::DrawRuntime rt(h.gfx, true, checks());
    cs::Piece arcs = ex::ring_arcs();
    arcs.draw->frame_ms = 4.0;   // a stated draw.frame_ms
    REQUIRE(rt.install(arcs, {}, 1).ok());
    give_arcs(rt, ex::arc_resources(), 1);
    for (int i = 0; i < kWindowFrames; ++i) {
        frame(h, rt);
        rt.frame_done(6.0);
    }
    REQUIRE(frame(h, rt).size() == 3);
    rt.frame_done(1.0);
    rt.frame_done(1.0);
    rt.frame_done(1.0);
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().warning.ok());
    CHECK(frame(h, rt).size() == 1);
}

TEST_CASE("a draw half without frame_ms warns when it draws less often than its panel asks, and clears by the same median") {
    Host h;
    cd::DrawRuntime rt(h.gfx, true, checks());
    cd::Instance a;
    a.program = "arcs";
    REQUIRE(rt.install(ex::ring_arcs(), a, 1).ok());
    give_arcs(rt, ex::arc_resources(), 1);
    cd::FrameInputs in;
    in.dt_s = 1.0 / 60.0;                       // the panel asks for a frame every 16.7 ms
    for (const double ms : {30.0, 30.0}) {      // two slow frames: the median waits for a third
        REQUIRE(frame(h, rt, in).size() == 1);
        rt.frame_done(ms);
    }
    CHECK(rt.status().warning.ok());
    REQUIRE(frame(h, rt, in).size() == 1);
    rt.frame_done(30.0);                        // the median of 3 frames, 30 ms, is over 16.7 ms
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().warning.code == cp::kProgramDrawOverTime);
    CHECK(rt.status().warning.message ==
          "arcs: its draw passes took a median of 30.0 ms of GPU time a frame, longer than the 16.7 ms between "
          "the frames of its panel, thus it draws less often than its panel asks");
    REQUIRE(frame(h, rt, in).size() == 1);
    rt.frame_done(2.0);                         // one fast frame does not move the median of 3
    CHECK(rt.status().warning.code == cp::kProgramDrawOverTime);
    REQUIRE(frame(h, rt, in).size() == 1);
    rt.frame_done(2.0);                         // two of the last three are in time: it clears
    CHECK(rt.status().warning.ok());
    // A slow panel (a frame every 100 ms) asks for less: 30 ms frames are in time for it.
    in.dt_s = 0.1;
    for (int i = 0; i < 5; ++i) {
        REQUIRE(frame(h, rt, in).size() == 1);
        rt.frame_done(30.0);
    }
    CHECK(rt.status().warning.ok());
}

TEST_CASE("a draw half without a stated frame_ms has no frame-time warning and measures no pass alone") {
    Host h;
    cd::DrawRuntime rt(h.gfx, true, checks());
    REQUIRE_FALSE(ex::ring_arcs().draw->frame_ms);
    REQUIRE(rt.install(ex::ring_arcs(), {}, 1).ok());
    give_arcs(rt, ex::arc_resources(), 1);
    CHECK(rt.status().frame_limit_ms == 0.0);   // no wish
    for (int i = 0; i < kWindowFrames + 10; ++i) {
        REQUIRE(frame(h, rt).size() == 1);      // never a frame that measures each pass alone
        rt.frame_done(20.0);                    // over the old default of 4 ms, under the heavy-frame rule
    }
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().frame_ms == 20.0);
    CHECK(rt.status().warning.ok());
}

TEST_CASE("a recovered panel interval clears its warning in the presence of one heavy frame") {
    Host h;
    cd::DrawRuntime rt(h.gfx, true, checks());
    REQUIRE(rt.install(ex::ring_arcs(), {}, 1).ok());
    give_arcs(rt, ex::arc_resources(), 1);
    cd::FrameInputs in;
    in.dt_s = 1.0 / 60.0;
    for (int i = 0; i < 3; ++i) {
        REQUIRE(frame(h, rt, in).size() == 1);
        rt.frame_done(30.0);
    }
    CHECK(rt.status().warning.code == cp::kProgramDrawOverTime);

    in.dt_s = 0.1;
    REQUIRE(frame(h, rt, in).size() == 1);
    rt.frame_done(30.0);
    CHECK(rt.status().warning.code == cp::kProgramDrawOverTime);
    REQUIRE(frame(h, rt, in).size() == 1);
    rt.frame_done(300.0);
    CHECK(rt.status().warning.ok());
}

TEST_CASE("a workspace piece's frame pending past the hang guard stops its program, and the other program of the panel goes on") {
    Host h;
    h.gfx.set_auto_complete(false);
    cd::DrawRuntime slow(h.gfx, true, checks()), other(h.gfx, true, checks());
    cd::Instance a, b;
    a.program = "slow";
    b.program = "other";
    REQUIRE(a.from == cs::PieceFrom::workspace);   // an instance that states no origin keeps the guards
    REQUIRE(slow.install(ex::ring_arcs(), a, 1).ok());
    REQUIRE(other.install(ex::attention_field(), b, 2).ok());
    give_arcs(slow, ex::arc_resources(), 1);
    const std::vector<float> pattern = ex::field_pattern();
    REQUIRE(other.set_resource(version("pattern", pattern, 1)).ok());
    REQUIRE(frame(h, slow).size() == 1);
    REQUIRE(frame(h, other).size() == 1);
    slow.frame_pending(400.0);
    CHECK(slow.status().state == cd::DrawState::running);
    slow.frame_pending(1000.5);   // late, not stopped
    CHECK(slow.status().state == cd::DrawState::running);
    CHECK(slow.late());
    slow.frame_pending(5000.5);   // no stop by the wall clock short of the hang guard
    slow.frame_pending(cd::kHangGuardMs);
    CHECK(slow.status().state == cd::DrawState::running);
    CHECK(slow.late());
    slow.frame_pending(cd::kHangGuardMs + 0.5);
    CHECK(slow.status().state == cd::DrawState::stopped);
    CHECK(slow.status().error.code == cp::kProgramDrawTimeout);
    CHECK(slow.status().error.message.find("Stopped slow:") == 0);
    CHECK(slow.status().error.message.find(guard_text()) != std::string::npos);
    CHECK_FALSE(slow.late());   // a stopped program holds no view
    CHECK(frame(h, other).size() == 1);
    CHECK(other.status().state == cd::DrawState::running);
}

TEST_CASE("a late frame waits for its GPU time: a busy GPU keeps the program, over 1 s of GPU time warns, the driver's end stops it") {
    Host h(64, 48, timed_caps());
    h.gfx.set_auto_complete(false);
    cd::DrawRuntime rt(h.gfx, true, checks());
    cd::Instance a;
    a.program = "arcs";
    REQUIRE(rt.install(ex::ring_arcs(), a, 1).ok());
    give_arcs(rt, ex::arc_resources(), 1);
    REQUIRE(frame(h, rt).size() == 1);
    // A training run holds the GPU: the frame waits 1.5 s by the wall clock but took 2 ms on it.
    CHECK_FALSE(rt.late());
    rt.frame_pending(kLateMs + 500.0);
    CHECK(rt.late());
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(frame(h, rt).empty());   // nothing more is submitted while the frame is late
    rt.frame_done(2.0, 1600.0);
    CHECK_FALSE(rt.late());
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().frame_ms == 2.0);
    // Late again and again under the same load: each frame is judged by its own GPU time.
    for (int k = 0; k < 4; ++k) {
        REQUIRE(frame(h, rt).size() == 1);
        rt.frame_pending(kLateMs + 200.0);
        rt.frame_done(2.0, 1300.0);
    }
    CHECK(rt.status().state == cd::DrawState::running);
    // A frame whose own GPU time is over 1 s warns on a workspace piece, which keeps drawing.
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_pending(kLateMs + 100.0);
    rt.frame_done(kLateMs + 250.0, kLateMs + 300.0);
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().error.ok());
    CHECK(rt.status().warning.code == cp::kProgramDrawOverTime);
    CHECK(rt.status().warning.message.find("of GPU time") != std::string::npos);
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_done(2.0, 3.0);   // within draw.frame_ms: the warning clears
    CHECK(rt.status().warning.ok());
    // A late frame that the driver ended gives no GPU time on a device that has timestamps: the
    // platform reports a failure, which stops the program.
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_pending(kLateMs + 500.0);
    rt.frame_done(-1.0, 2500.0);
    CHECK(rt.status().state == cd::DrawState::stopped);
    CHECK(rt.status().error.code == cp::kProgramDrawTimeout);
    CHECK(rt.status().error.message.find("the driver ended it") != std::string::npos);
}

TEST_CASE("a frame over 1 s of GPU time warns on a workspace piece also when no poll saw it late") {
    Host h(64, 48, timed_caps());
    h.gfx.set_auto_complete(false);
    cd::DrawRuntime rt(h.gfx, true, checks());
    cd::Instance a;
    a.program = "arcs";
    REQUIRE(rt.install(ex::ring_arcs(), a, 1).ok());
    give_arcs(rt, ex::arc_resources(), 1);
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_pending(900.0);         // the last poll before it completed: not late yet
    rt.frame_done(1500.0, 1600.0);
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().error.ok());
    CHECK(rt.status().warning.code == cp::kProgramDrawOverTime);
    CHECK(rt.status().warning.where == "draw");
    CHECK(rt.status().warning.message == "arcs: a frame of its draw passes took 1500.0 ms of GPU time, above 1 s");
}

TEST_CASE("heavy frames in a row warn on a workspace piece once their GPU time passes 1 s, and a light frame ends the row") {
    Host h(64, 48, timed_caps());
    h.gfx.set_auto_complete(false);
    cd::DrawRuntime rt(h.gfx, true, checks());
    cd::Instance a;
    a.program = "arcs";
    REQUIRE(rt.install(ex::ring_arcs(), a, 1).ok());
    give_arcs(rt, ex::arc_resources(), 1);
    // A busy GPU delays light frames by the wall clock: they never count.
    for (int k = 0; k < 10; ++k) {
        REQUIRE(frame(h, rt).size() == 1);
        rt.frame_pending(1500.0);
        rt.frame_done(3.0, 1600.0);
    }
    // Frames of 400 ms, a light one between them, then frames of 900 ms of GPU time.
    for (const double ms : {400.0, 400.0, 3.0, 400.0, 400.0}) {
        REQUIRE(frame(h, rt).size() == 1);
        rt.frame_done(ms, ms + 50.0);
    }
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().warning.ok());
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_done(400.0, 450.0);   // three in a row: 1,200 ms together
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().error.ok());
    CHECK(rt.status().warning.code == cp::kProgramDrawOverTime);
    CHECK(rt.status().warning.message ==
          "arcs: 3 frames of its draw passes in a row took 1200.0 ms of GPU time together, above 1 s");
    REQUIRE(frame(h, rt).size() == 1);   // the frames finished: it keeps drawing
    rt.frame_done(3.0, 4.0);
    CHECK(rt.status().warning.ok());
    // A program just under 1 s of GPU time a frame warns at its second frame.
    REQUIRE(rt.install(ex::ring_arcs(), a, 1).ok());
    give_arcs(rt, ex::arc_resources(), 1);
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_pending(1100.0);
    rt.frame_done(900.0, 1200.0);
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().warning.ok());
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_done(900.0, 950.0);
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().warning.code == cp::kProgramDrawOverTime);
}

TEST_CASE("a frame whose time the backend no longer keeps is done, and neither stops nor counts") {
    Host h(64, 48, timed_caps());
    h.gfx.set_auto_complete(false);
    cd::DrawRuntime rt(h.gfx, true, checks());
    cd::Instance a;
    a.program = "arcs";
    REQUIRE(rt.install(ex::ring_arcs(), a, 1).ok());
    give_arcs(rt, ex::arc_resources(), 1);
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_pending(kLateMs + 100.0);   // late at the last poll, then the panel was not drawn for a while
    rt.frame_done(gfx::kGpuMsForgotten, 60000.0);
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().frame_ms < 0);   // nothing measured
    REQUIRE(frame(h, rt).size() == 1);   // it submits again
    rt.frame_done(2.0, 3.0);
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().frame_ms == 2.0);
}

TEST_CASE("without GPU time, three late frames in a row warn on a workspace piece, and a frame in time ends the row") {
    Host h;
    h.gfx.set_auto_complete(false);
    cd::DrawRuntime rt(h.gfx, true, checks());
    cd::Instance a;
    a.program = "arcs";
    REQUIRE(rt.install(ex::ring_arcs(), a, 1).ok());
    give_arcs(rt, ex::arc_resources(), 1);
    const auto late = [&] {
        REQUIRE(frame(h, rt).size() == 1);
        rt.frame_pending(kLateMs + 100.0);
        rt.frame_done(-1.0, kLateMs + 200.0);
    };
    for (int k = 0; k < kLateFrames - 1; ++k) late();
    CHECK(rt.status().state == cd::DrawState::running);
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_done(-1.0, 3.0);   // in time: the row starts again
    for (int k = 0; k < kLateFrames - 1; ++k) late();
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().warning.ok());
    // A frame that waited behind a late one, and was never seen late, neither counts nor ends the row.
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_done(-1.0, 1100.0);
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().warning.ok());
    late();
    // Those frames finished, thus nothing hangs: a warning, and the program keeps drawing.
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().error.ok());
    CHECK(rt.status().warning.code == cp::kProgramDrawOverTime);
    CHECK(rt.status().warning.message == "arcs: 3 frames of its draw passes in a row did not finish in 1 s");
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_done(-1.0, 17.0);   // done in time: the warning clears
    CHECK(rt.status().warning.ok());
}

TEST_CASE("without GPU time, a light frame that the host sees done a frame later never counts as over its time") {
    Host h;
    h.gfx.set_auto_complete(false);
    REQUIRE_FALSE(h.gfx.caps().has(gfx::kCapTimestamps));
    cd::DrawRuntime rt(h.gfx, true, checks());
    cd::Instance a;
    a.program = "arcs";
    REQUIRE(rt.install(ex::ring_arcs(), a, 1).ok());
    give_arcs(rt, ex::arc_resources(), 1);
    // A browser polls once a frame: 17 ms from the submit until seen done, far above the 4 ms limit.
    for (int i = 0; i < 3 * kWindowFrames; ++i) {
        REQUIRE(frame(h, rt).size() == 1);
        rt.frame_done(-1.0, 17.0);
    }
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().frame_ms < 0);   // unknown: the panel's sum of frame times skips it
    // Frames over 250 ms of that time, 30 in a row, warn while the program keeps drawing.
    for (int i = 0; i < kWindowFrames; ++i) {
        REQUIRE(frame(h, rt).size() == 1);
        rt.frame_done(-1.0, 300.0);
    }
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().error.ok());
    CHECK(rt.status().warning.code == cp::kProgramDrawOverTime);
    CHECK(rt.status().warning.where == "draw");
    CHECK(rt.status().warning.message.find("gives no GPU time") != std::string::npos);
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_done(-1.0, 17.0);
    CHECK(rt.status().warning.ok());
}

TEST_CASE("a library piece has no time-based stop: heavy frames, late frames and a long pending frame keep it running") {
    cd::Instance a;
    a.program = "arcs";
    a.from = cs::PieceFrom::library;
    // Heavy frames on a backend with timestamps: no warning of their own, and no stop.
    {
        Host h(64, 48, timed_caps());
        h.gfx.set_auto_complete(false);
        cd::DrawRuntime rt(h.gfx, true, checks());
        REQUIRE(rt.install(ex::ring_arcs(), a, 1).ok());
        give_arcs(rt, ex::arc_resources(), 1);
        for (int k = 0; k < 5; ++k) {
            REQUIRE(frame(h, rt).size() == 1);
            rt.frame_pending(1500.0);
            rt.frame_done(1500.0, 1600.0);
        }
        CHECK(rt.status().state == cd::DrawState::running);
        CHECK(rt.status().error.ok());
        CHECK(rt.status().warning.ok());
        // A frame pending far past the hang guard: late, not stopped, and nothing piles up behind it.
        REQUIRE(frame(h, rt).size() == 1);
        rt.frame_pending(4 * cd::kHangGuardMs);
        CHECK(rt.status().state == cd::DrawState::running);
        CHECK(rt.late());
        CHECK(frame(h, rt).empty());
        // Done at last: it draws again.
        rt.frame_done(3.0, 4 * cd::kHangGuardMs + 100.0);
        CHECK_FALSE(rt.late());
        CHECK(rt.status().state == cd::DrawState::running);
        REQUIRE(frame(h, rt).size() == 1);
        // A late frame that the driver ended is a failure that the platform reports: it stops a
        // library piece too.
        rt.frame_pending(1500.0);
        rt.frame_done(-1.0, 2500.0);
        CHECK(rt.status().state == cd::DrawState::stopped);
        CHECK(rt.status().error.code == cp::kProgramDrawTimeout);
        CHECK(rt.status().error.message.find("the driver ended it") != std::string::npos);
        CHECK_FALSE(rt.late());
    }
    // Late frames in a row without timestamps: no warning of their own, and no stop.
    {
        Host h;
        h.gfx.set_auto_complete(false);
        cd::DrawRuntime rt(h.gfx, true, checks());
        REQUIRE(rt.install(ex::ring_arcs(), a, 1).ok());
        give_arcs(rt, ex::arc_resources(), 1);
        for (int k = 0; k < 6; ++k) {
            REQUIRE(frame(h, rt).size() == 1);
            rt.frame_pending(1100.0);
            rt.frame_done(-1.0, 1200.0);
        }
        CHECK(rt.status().state == cd::DrawState::running);
        CHECK(rt.status().error.ok());
        CHECK(rt.status().warning.ok());
    }
}

TEST_CASE("an inline piece has the workspace's rules of time: it warns on late frames and stops on the hang guard") {
    Host h;
    h.gfx.set_auto_complete(false);
    cd::DrawRuntime rt(h.gfx, true, checks());
    cd::Instance a;
    a.program = "arcs";
    a.from = cs::PieceFrom::inline_piece;
    REQUIRE(rt.install(ex::ring_arcs(), a, 1).ok());
    give_arcs(rt, ex::arc_resources(), 1);
    for (int k = 0; k < kLateFrames; ++k) {
        REQUIRE(frame(h, rt).size() == 1);
        rt.frame_pending(kLateMs + 100.0);
        rt.frame_done(-1.0, kLateMs + 200.0);
    }
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().warning.code == cp::kProgramDrawOverTime);
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_pending(cd::kHangGuardMs + 0.5);
    CHECK(rt.status().state == cd::DrawState::stopped);
    CHECK(rt.status().error.code == cp::kProgramDrawTimeout);
    CHECK(rt.status().error.message.find(guard_text()) != std::string::npos);
}

TEST_CASE("a refused frame is an error of its program only") {
    Host h;
    cd::DrawRuntime rt(h.gfx, true, checks());
    cd::Instance in;
    in.program = "tower_arcs";
    REQUIRE(rt.install(ex::ring_arcs(), in, 1).ok());
    rt.frame_refused("a bind group was released");
    CHECK(rt.status().state == cd::DrawState::stopped);
    CHECK(rt.status().error.code == cp::kProgramLayerRefused);
}

TEST_CASE("the panel's rule warns on a program after one measured frame and clears when under budget") {
    Host h;
    cd::DrawRuntime rt(h.gfx, true, checks());
    cd::Instance in;
    in.program = "tower_arcs";
    REQUIRE(rt.install(ex::ring_arcs(), in, 1).ok());
    give_arcs(rt, ex::arc_resources(), 1);
    rt.request_warning(cp::kProgramDrawOverTime, "the programs of its panel took 18.0 ms a frame, above 16.7 ms");
    REQUIRE(frame(h, rt).size() == 3);
    rt.frame_done(3.0);
    rt.frame_done(2.0);
    rt.frame_done(1.0);
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().error.ok());
    CHECK(rt.status().frame_ms == 3.0 + 2.0 + 1.0);
    CHECK(rt.status().warning.code == cp::kProgramDrawOverTime);
    CHECK(rt.status().warning.where == "draw.passes[0]");
    CHECK(rt.status().warning.message.find("above 16.7 ms") != std::string::npos);
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_done(2.0);
    CHECK(rt.status().warning.code == cp::kProgramDrawOverTime);
    rt.clear_panel_warning();
    CHECK(rt.status().warning.ok());
}
