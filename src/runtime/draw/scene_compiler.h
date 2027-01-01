// One compile service per native device. A view owns a ticket for its current source.
#pragma once

#include "compute/gfx/program_factory.h"
#include "compute/programs/pieces.h"

#include <array>
#include <atomic>
#include <set>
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
    friend class SceneCheck;
    struct State;
    std::shared_ptr<State> state_;
};
using SceneTicket = std::shared_ptr<SceneCompile>;

// An exact read owns all programs it encounters, including across canvas and view replacement.
// Only its frame owner enters the scope. A worker signals the next turn through a weak event.
class SceneCheck {
public:
    class Scope {
    public:
        explicit Scope(SceneCheck& check);
        ~Scope();
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
    private:
        SceneCheck* previous_;
    };

    explicit SceneCheck(std::shared_ptr<std::atomic_bool> ready) : ready_(std::move(ready)) {}
    static void prepare(const SceneTicket&, bool interactive);
    static bool pending();

private:
    static thread_local SceneCheck* current_;
    std::shared_ptr<std::atomic_bool> ready_;
    std::set<SceneTicket> pins_;
    bool waiting_ = false;
};

class SceneCompiler final : public caliper_gfx::CompileService {
public:
    using Build = std::function<SceneResult(const SceneFactory&)>;
    explicit SceneCompiler(SceneFactory factory, std::function<void()> notify = {});
    ~SceneCompiler() override;
    SceneTicket request(std::string key, Build build);
    // The generated shader table and all its referenced storage have static lifetime.
    SceneTicket generated(const caliper_gfx::ProgramDesc& program);
    // All views of a device share the initial requests, including refusals.
    bool prepare_scene(const std::function<std::vector<SceneTicket>()>& shapes,
                       const caliper_gfx::ProgramDesc* programs, bool interactive);
    void device_lost() override;
    void join();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Generated compute programs share the same ticket until their owner releases the handles.
struct SceneCompute {
    SceneTicket ticket;
    std::string error;
    bool prepare(caliper_gfx::Backend&, const caliper_gfx::ProgramDesc&,
                 caliper_gfx::Program&, caliper_gfx::Pipeline&);
};

// The backend owns the service. A view drops its ticket to withdraw from a shared compile.
SceneCompiler* scene_compiler(caliper_gfx::Backend& backend);
// Draws on the recording backend use its own commands unless it has a compiler.
SceneCompiler* draw_compiler(caliper_gfx::Backend& backend);

}  // namespace caliper_draw
