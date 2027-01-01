// Scene compilation and frame progress on a recording device.
#include "runtime/draw/scene_compiler.h"

#include "compute/gfx/gfx.h"
#include "compute/gfx/recording_backend.h"
#include "compute/programs/pieces.h"
#include "compute/programs/sandbox.h"
#include "core/commands/command.h"
#include "core/commands/queue.h"
#include "core/commands/registry.h"
#include "gpu/shaders/generated/programs_webgpu.h"
#include "support/gfx/draw_runtime_fixtures.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

namespace cb = caliper_builder;
namespace cd = caliper_draw;
namespace gfx = caliper_gfx;
using gfx::shaders::ProgramId;

constexpr gfx::EntryDesc entries[] = {{"vs", gfx::kStageVertex}, {"fs", gfx::kStageFragment}};
constexpr char source[] = R"(
@vertex fn vs() -> @builtin(position) vec4<f32> { return vec4<f32>(0., 0., 0., 1.); }
@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.); }
)";
constexpr char pick_source[] = R"(
struct Pixel { @location(0) color: vec4<f32>, @location(1) id: vec2<u32> }
@vertex fn vs() -> @builtin(position) vec4<f32> { return vec4<f32>(0., 0., 0., 1.); }
@fragment fn fs() -> Pixel { return Pixel(vec4<f32>(1.), vec2<u32>(1u)); }
)";

gfx::ProgramDesc program(const char* text = source) {
    return {"scene", entries, 2, nullptr, 0, text};
}

gfx::RenderPipelineDesc render(bool depth = false, bool id = false) {
    gfx::RenderPipelineDesc d;
    d.vertex_entry = "vs";
    d.fragment_entry = "fs";
    d.depth = depth;
    d.id_target = id;
    return d;
}

struct Trace {
    bool wrong_thread = false;
    bool finished = false;
    std::vector<std::string> translations, programs, computes;
    std::vector<std::pair<bool, bool>> renders;

    void record(const cb::programs::Composed& s) { translations.push_back(s.text); }
    void record(const gfx::RenderPipelineDesc& d) { renders.emplace_back(d.depth, d.id_target); }
    void record(const gfx::ComputePipelineDesc& d) { computes.emplace_back(d.entry); }
};

// Observe the factory calls. The recording device still prepares the
// objects that the frame must adopt.
class TestCompiler {
    std::mutex mutex_;
    std::condition_variable changed_;
    bool started_ = false;
    bool released_ = false;
    bool notified_ = false;
    Trace trace_;
    std::thread::id worker_;
    std::shared_ptr<std::atomic<bool>> exited_ = std::make_shared<std::atomic<bool>>(false);

    void check_thread() {
        const auto here = std::this_thread::get_id();
        if (worker_ == std::thread::id{} && here != frame) {
            worker_ = here;
            // A join must observe thread exit, even if the last compile already returned.
            struct OnExit {
                std::shared_ptr<std::atomic<bool>> flag;
                ~OnExit() { flag->store(true); }
            };
            thread_local OnExit on_exit{exited_};
        }
        if (here == frame || here != worker_) {
            trace_.wrong_thread = true;
            changed_.notify_all();
        }
    }

    template<class F>
    auto watch(F create) {
        return [this, create = std::move(create)](const auto& desc, auto&&... args) {
            {
                std::lock_guard lock(mutex_);
                check_thread();
                trace_.record(desc);
            }
            return create(desc, std::forward<decltype(args)>(args)...);
        };
    }

public:
    const std::thread::id frame = std::this_thread::get_id();

    auto factory(gfx::RecordingBackend& backend) {
        auto f = cd::scene_compile_factory(backend);
        f.translate = watch(std::move(f.translate));
        f.program = [this, create = std::move(f.program)](const gfx::ProgramDesc& d, auto&&... args) {
            {
                std::unique_lock lock(mutex_);
                check_thread();
                trace_.programs.emplace_back(d.wgsl ? d.wgsl : "");
                started_ = true;
                changed_.notify_all();
                // A synchronous call cannot wait for its own caller to release it.
                changed_.wait(lock, [&] { return released_ || trace_.wrong_thread; });
            }
            auto result = create(d, std::forward<decltype(args)>(args)...);
            std::lock_guard lock(mutex_);
            trace_.finished = true;
            return result;
        };
        f.render = watch(std::move(f.render));
        f.compute = watch(std::move(f.compute));
        return f;
    }

    bool held() {
        std::unique_lock lock(mutex_);
        // An early refusal also wakes the test, but cannot count as a compile.
        changed_.wait(lock, [&] { return started_ || trace_.wrong_thread || notified_; });
        return started_ && !trace_.wrong_thread && !released_ && !trace_.finished && !notified_;
    }

    void release() {
        std::lock_guard lock(mutex_);
        released_ = true;
        changed_.notify_all();
    }

    void notify() {
        std::lock_guard lock(mutex_);
        notified_ = true;
        changed_.notify_all();
    }

    bool wait_for_result() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [&] { return notified_ || trace_.wrong_thread; });
        notified_ = false;
        return !trace_.wrong_thread;
    }

    Trace trace() {
        std::lock_guard lock(mutex_);
        return trace_;
    }

    bool exited() const { return exited_->load(); }
};

struct Bench {
    caliper_test_draw_runtime::Host host;
    cb::CommandRegistry registry;
    cb::CommandQueue queue{registry};
    TestCompiler calls;
    cd::SceneCompiler compiler{calls.factory(host.gfx), [this] { calls.notify(); }};
    std::vector<std::pair<std::string, std::uint64_t>> adopted;

    struct Request {
        std::uint64_t revision;
        cd::SceneTicket ticket;
    };
    std::map<std::string, Request> requests;

    Bench() { queue.bind_to_current_thread(); }

    ~Bench() {
        // A failed assertion must also free the worker before its owner joins it.
        calls.release();
    }

    void drain() {
        queue.drain();
        for (auto it = requests.begin(); it != requests.end();) {
            auto result = it->second.ticket->result();
            if (!result) { ++it; continue; }
            REQUIRE(std::this_thread::get_id() == calls.frame);
            REQUIRE_MESSAGE(result->error.ok(), result->error.message);
            REQUIRE(result->passes.size() == 1);
            const auto& pass = result->passes.front();
            const auto handle = host.gfx.adopt(pass.program);
            REQUIRE_MESSAGE(host.gfx.alive(handle), host.gfx.last_error());
            const auto pipe = host.gfx.adopt(handle, pass.pipelines.front());
            REQUIRE_MESSAGE(host.gfx.alive(pipe), host.gfx.last_error());
            adopted.emplace_back(it->first, it->second.revision);
            host.gfx.release(pipe);
            host.gfx.release(handle);
            it = requests.erase(it);
        }
    }

    // These fixtures have static entries and layouts. The source belongs to the caller.
    template<class Pipeline>
    bool request(const char* view, std::uint64_t revision, gfx::ProgramDesc d, Pipeline pipeline) {
        const std::string text = d.wgsl;
        std::string key = text;
        if constexpr (std::is_same_v<Pipeline, gfx::RenderPipelineDesc>) {
            key += char(pipeline.depth);
            key += char(pipeline.id_target);
        } else {
            key += pipeline.entry;
        }
        auto ticket = compiler.request(std::move(key), [=](const cd::SceneFactory& factory) mutable {
            cd::SceneResult result;
            auto& pass = result.passes.emplace_back();
            cb::programs::Composed composed;
            composed.text = text;
            result.error = factory.translate(composed, [&] {
                return cb::programs::compile_and_reflect(text).verdict;
            });
            if (!result.error.ok()) return result;
            d.wgsl = text.c_str();
            auto& why = result.error.message;
            pass.program = factory.program(d, why);
            if (pass.program.object) {
                if constexpr (std::is_same_v<Pipeline, gfx::RenderPipelineDesc>)
                    pass.pipelines.front() = factory.render(pipeline, pass.program, why);
                else
                    pass.pipelines.front() = factory.compute(pipeline, pass.program, why);
            }
            if (!pass.pipelines.front().object) result.error.code = cb::programs::kProgramLayerRefused;
            return result;
        });
        if (!ticket) return false;
        requests[view] = {revision, std::move(ticket)};
        return true;
    }

    void receive(std::size_t replies = 1) {
        const auto expected = adopted.size() + replies;
        do {
            REQUIRE(calls.wait_for_result());
            drain();
        } while (adopted.size() < expected);
        REQUIRE(adopted.size() == expected);
        CHECK_FALSE(calls.trace().wrong_thread);
    }

    gfx::Serial frame() {
        drain();
        gfx::Frame next;
        next.render(gfx::DrawList(gfx::RenderTarget{host.target.color}));
        const auto serial = host.gfx.submit(std::move(next));
        REQUIRE_MESSAGE(serial != 0, host.gfx.last_error());
        REQUIRE(host.gfx.completed(serial));
        return serial;
    }

    bool compute(const char* view, ProgramId id) {
        const auto& d = gfx::shaders::kWebgpuPrograms[static_cast<std::size_t>(id)];
        return request(view, 1, d, gfx::ComputePipelineDesc{{}, d.entries[0].name});
    }
};

TEST_CASE("FramesDuringCompile") {
    Bench b;
    REQUIRE(b.request("panel", 1, program(), render()));
    REQUIRE(b.calls.held());
    const auto first = b.frame();
    cb::CommandInvocation read;
    read.name = "history.list";
    auto reply = b.queue.submit(std::move(read));
    const auto next = b.frame();
    CHECK(next > first);
    CHECK(reply.get().ok);
    CHECK(b.adopted.empty());
    CHECK(b.calls.held());

    b.calls.release();
    b.receive();
    CHECK(b.calls.trace().finished);
    CHECK(b.adopted.front().first == "panel");
}

TEST_CASE("NoFrameCompile") {
    Bench b;
    b.calls.release();
    REQUIRE(b.request("draw", 1, program(), render()));
    b.receive();
    REQUIRE(b.compute("region", ProgramId::region_mask));
    b.receive();
    const auto trace = b.calls.trace();
    REQUIRE_FALSE(trace.translations.empty());
    CHECK(trace.translations.front() == source);
    CHECK(trace.programs.size() == 2);
    CHECK(trace.renders.size() == 1);
    CHECK(trace.computes.size() == 1);
    // Legacy creation bypasses the private factory. Adoption must use neither hook.
    const auto create = gfx::RecordingBackend::OpKind::Create;
    CHECK(b.host.gfx.count(create, gfx::HandleKind::Program) == 0);
    CHECK(b.host.gfx.count(create, gfx::HandleKind::Pipeline) == 0);
}

TEST_CASE("AllVariants") {
    Bench b;
    b.calls.release();
    // Install uses both attachments. A later draw can omit either or both.
    const std::vector<std::pair<bool, bool>> targets{
        {true, true}, {true, false}, {false, true}, {false, false}
    };
    for (const auto& [depth, id] : targets) {
        REQUIRE(b.request("pick", 1, program(pick_source), render(depth, id)));
        b.receive();
    }
    CHECK(b.calls.trace().renders == targets);
    REQUIRE(b.request("offscreen", 1, program(), render()));
    b.receive();
    REQUIRE(b.compute("region", ProgramId::region_mask));
    b.receive();
    const auto trace = b.calls.trace();
    REQUIRE(trace.renders.size() == targets.size() + 1);
    CHECK(trace.renders.back() == std::make_pair(false, false));
    REQUIRE(trace.computes.size() == 1);
    CHECK(trace.computes.front() == "caliper_region_mask");
}

TEST_CASE("MaskAndColormap") {
    Bench b;
    REQUIRE(b.compute("selection", ProgramId::key_mask));
    REQUIRE(b.calls.held());
    REQUIRE(b.compute("colors", ProgramId::colormap_texture));
    b.frame();
    CHECK(b.adopted.empty());
    b.calls.release();
    b.receive(2);
    const auto trace = b.calls.trace();
    const std::vector<std::string> entries_used{"key_mask_op", "cs_colormap_texture"};
    CHECK(std::is_permutation(trace.computes.begin(), trace.computes.end(),
                              entries_used.begin(), entries_used.end()));
    CHECK(trace.programs.size() == entries_used.size());
    CHECK(trace.renders.empty());
}

TEST_CASE("SharedOnce") {
    Bench b;
    REQUIRE(b.request("left", 1, program(), render()));
    REQUIRE(b.calls.held());
    // Labels and local revision numbers differ, but the source and layout match.
    auto same = program();
    same.label = "other view";
    REQUIRE(b.request("right", 2, same, render()));
    b.calls.release();
    b.receive(2);
    std::sort(b.adopted.begin(), b.adopted.end());
    const decltype(b.adopted) expected{{"left", 1}, {"right", 2}};
    CHECK(b.adopted == expected);
    const auto trace = b.calls.trace();
    CHECK(trace.translations.size() == 1);
    CHECK(trace.programs.size() == 1);
    CHECK(trace.renders.size() == 1);
}

TEST_CASE("LatestWins") {
    Bench b;
    REQUIRE(b.request("panel", 1, program(), render()));
    REQUIRE(b.calls.held());
    SUBCASE("active compile and superseded queued revision") {
        REQUIRE(b.request("panel", 2, program(pick_source), render(true, true)));
    }
    SUBCASE("completed result before the next drain") {
        b.calls.release();
        REQUIRE(b.calls.wait_for_result());
    }
    const std::string latest = std::string(source) + "\n// latest";
    std::string input = latest;
    REQUIRE(b.request("panel", 3, program(input.c_str()), render()));
    // The descriptor borrows its text only for the request.
    input.front() = '!';
    b.calls.release();
    b.receive();
    CHECK(b.adopted.front().second == 3);
    const std::vector<std::string> expected{source, latest};
    const auto trace = b.calls.trace();
    CHECK(trace.translations == expected);
    CHECK(trace.programs == expected);
}

TEST_CASE("A compiler exception refuses one request and leaves the worker ready") {
    cd::SceneCompiler compiler({});
    auto bad = compiler.request("bad", [](const auto&) -> cd::SceneResult {
        throw std::runtime_error("Invalid entry point.");
    });
    REQUIRE(bad);
    bad->wait();
    REQUIRE(bad->result());
    CHECK(bad->result()->error.code == cb::programs::kProgramLayerRefused);
    CHECK(bad->result()->error.message == "Invalid entry point.");
    auto good = compiler.request("good", [](const auto&) { return cd::SceneResult{}; });
    REQUIRE(good);
    good->wait();
    REQUIRE(good->result());
    CHECK(good->result()->error.ok());
}

TEST_CASE("LossAndJoin") {
    Bench b;
    REQUIRE(b.request("active", 1, program(), render()));
    REQUIRE(b.calls.held());
    REQUIRE(b.compute("queued", ProgramId::key_mask));
    b.compiler.device_lost();
    CHECK_FALSE(b.compute("after loss", ProgramId::colormap_texture));
    CHECK_FALSE(b.calls.trace().finished);
    CHECK_FALSE(b.calls.exited());
    b.calls.release();
    b.compiler.join();
    CHECK(b.calls.exited());
    const auto trace = b.calls.trace();
    CHECK(trace.finished);
    CHECK_FALSE(trace.wrong_thread);
    CHECK(trace.programs.size() == 1);
    CHECK(trace.computes.empty());
    for (const auto& [view, request] : b.requests) {
        const auto result = request.ticket->result();
        REQUIRE(result);
        CHECK_FALSE(result->error.ok());
        CHECK(result->passes.empty());
    }
}

}  // namespace
