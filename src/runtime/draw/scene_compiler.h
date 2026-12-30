// One compile service per native device. A view owns a ticket for its current source.
#pragma once

#include "compute/gfx/program_factory.h"
#include "compute/programs/pieces.h"

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace caliper_draw {

struct SceneFactory {
    using Verdict = caliper_builder::programs::Verdict;
    using Translation = std::function<Verdict()>;
    std::function<Verdict(const caliper_builder::programs::Composed&, const Translation&)> translate;
    std::function<caliper_gfx::PreparedProgram(const caliper_gfx::ProgramDesc&, std::string&)> program;
    std::function<caliper_gfx::PreparedPipeline(const caliper_gfx::RenderPipelineDesc&,
                  const caliper_gfx::PreparedProgram&, std::string&)> render;
    std::function<caliper_gfx::PreparedPipeline(const caliper_gfx::ComputePipelineDesc&,
                  const caliper_gfx::PreparedProgram&, std::string&)> compute;
};
SceneFactory scene_compile_factory(caliper_gfx::Backend&);

struct ScenePass {
    caliper_gfx::PreparedProgram program;
    // Bit zero selects depth. Bit one selects the ID attachment.
    std::array<caliper_gfx::PreparedPipeline, 4> pipelines;
    std::vector<caliper_gfx::BindingDesc> bindings;
    std::vector<std::string> names;
};

struct SceneResult {
    SceneFactory::Verdict error;
    std::vector<ScenePass> passes;
};

class SceneCompile {
public:
    std::shared_ptr<const SceneResult> result() const;
    // Only a headless owner can wait. A frame reads result() and returns to its caller.
    void wait() const;

private:
    friend class SceneCompiler;
    struct State;
    std::shared_ptr<State> state_;
};
using SceneTicket = std::shared_ptr<SceneCompile>;

class SceneCompiler final : public caliper_gfx::CompileService {
public:
    using Build = std::function<SceneResult(const SceneFactory&)>;
    explicit SceneCompiler(SceneFactory factory, std::function<void()> notify = {});
    ~SceneCompiler() override;
    SceneTicket request(std::string key, Build build);
    // The generated shader table and all its referenced storage have static lifetime.
    SceneTicket generated(const caliper_gfx::ProgramDesc& program);
    void device_lost() override;
    void join();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The backend owns the service. A view drops its ticket to withdraw from a shared compile.
SceneCompiler* scene_compiler(caliper_gfx::Backend& backend);

}  // namespace caliper_draw
