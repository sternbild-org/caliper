// Native shader creation and adoption use the device of the hidden graphics suite.
#include "gpu/shaders/generated/programs.h"
#include "protocol/base/load_log.h"
#include "runtime/draw/scene_compiler.h"
#include "support/gfx/backend.h"
#include "support/gpu_skip.h"

#include <doctest/doctest.h>
#include <fstream>
#include <sstream>
#include <thread>

caliper_host::HostRenderer* scene_renderer();

namespace {
TEST_CASE("Native scene programs compile on one worker and adopt on the frame") {
    auto* renderer = scene_renderer();
    if (!renderer) CALIPER_SKIP_NO_GPU("no native renderer");
    auto& gfx = *renderer->gfx();
    auto* compiler = caliper_draw::scene_compiler(gfx);
    REQUIRE(compiler);
    const auto* programs = renderer->scene_programs();
    REQUIRE(programs);
    const auto* log = std::getenv(caliper_env::kLoadLog);
    REQUIRE(log);
    std::ifstream spans(log);
    REQUIRE(spans);
    spans.seekg(0, std::ios::end);
    using caliper_gfx::shaders::ProgramId;
    std::vector<std::string> expected;
    for (auto id : {ProgramId::key_mask, ProgramId::colormap_texture}) {
        const auto& desc = programs[static_cast<size_t>(id)];
        auto ticket = compiler->generated(desc);
        REQUIRE(ticket);
        ticket->wait();
        const auto result = ticket->result();
        REQUIRE_MESSAGE(result->error.ok(), result->error.message);
        const auto& pass = result->passes.at(0);
        auto program = gfx.adopt(pass.program);
        REQUIRE_MESSAGE(gfx.alive(program), gfx.last_error());
        auto pipeline = gfx.adopt(program, pass.pipelines[0]);
        REQUIRE_MESSAGE(gfx.alive(pipeline), gfx.last_error());
        gfx.release(pipeline);
        gfx.release(program);
        expected.emplace_back(std::string("shader.create/") + desc.label);
        expected.emplace_back(std::string("pipeline.create/") + desc.label);
    }

    std::vector<std::string> stages;
    std::string worker;
    const auto frame = std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id()));
    for (std::string row; std::getline(spans, row);) {
        std::istringstream in(row);
        std::string stage, label;
        std::getline(in, stage, '\t');
        if (stage != "shader.create" && stage != "pipeline.create") continue;
        std::getline(in, label, '\t');
        stages.push_back(stage + "/" + label);
        const auto thread = row.substr(row.rfind('\t') + 1);
        if (worker.empty()) worker = thread;
        CHECK(thread != frame);
        CHECK(thread == worker);
    }
    CHECK(stages == expected);
}
}  // namespace
