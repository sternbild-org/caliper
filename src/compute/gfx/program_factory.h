// Private native objects have no slots. Only the device that made them can adopt them.
#pragma once

#include "compute/gfx/gfx.h"

namespace caliper_gfx {

struct PreparedProgram {
    std::shared_ptr<const ProgramInfo> layout;
    std::shared_ptr<void> object;
    const void* device = nullptr;
};

struct PreparedPipeline {
    std::shared_ptr<const PipelineInfo> layout;
    std::shared_ptr<void> object;
};

// A factory owns its device and private caches. It never borrows a queue or a Backend.
class ProgramFactory {
public:
    ProgramFactory(const void* device, const Limits& limits) : device_(device), limits_(limits) {}
    virtual ~ProgramFactory() = default;
    PreparedProgram program(const ProgramDesc&, std::string& error);
    PreparedPipeline render(const RenderPipelineDesc&, const PreparedProgram&, std::string& error);
    PreparedPipeline compute(const ComputePipelineDesc&, const PreparedProgram&, std::string& error);

protected:
    virtual std::shared_ptr<void> make_program(const ProgramDesc&, std::string*) = 0;
    virtual std::shared_ptr<void> make_render(const RenderPipelineDesc&, const PreparedProgram&, std::string*) = 0;
    virtual std::shared_ptr<void> make_compute(const ComputePipelineDesc&, const PreparedProgram&, std::string*) = 0;

private:
    const void* device_;
    Limits limits_;
};

}  // namespace caliper_gfx
