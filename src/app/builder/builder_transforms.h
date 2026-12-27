// BuilderTransforms keeps the intermediate shapes and the last clamp note on the frame thread.
// It computes each step and asks the pane to apply the edit before it records a note.
#pragma once

#include "app/builder/builder_port.h"
#include "app/builder/builder_sources.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace caliper_host {

class BuilderTransforms {
public:
    using Apply = std::function<bool(const nlohmann::json&)>;

    const std::string& note() const { return transform_note_; }
    size_t note_step() const { return transform_note_step_; }
    void clear_note() { transform_note_.clear(); }
    void reset_shapes() { shapes_.reset(); }
    const std::vector<PaneShape>& shapes(const caliper_builder::blueprint::Blueprint* open,
        const caliper_builder::blueprint::Source* source, const PaneSource* row, const BuilderPort& port);

    static std::vector<std::string> axes(const std::vector<PaneShape>& shapes, size_t index);
    static std::vector<int64_t> chosen(const caliper_builder::blueprint::Transform& step, int64_t rank);
    static std::string range(const std::vector<PaneShape>& shapes, size_t index, int64_t axis);
    bool set_index(const caliper_builder::blueprint::Transform& step, const std::vector<PaneShape>& shapes,
                   size_t index, int64_t value, const Apply& apply);
    bool set_axis(const caliper_builder::blueprint::Transform& step, const std::vector<PaneShape>& shapes,
                  size_t index, int64_t axis, const Apply& apply);

    static nlohmann::json append(const caliper_builder::blueprint::Source& source, const nlohmann::json& step);
    static nlohmann::json replace(const caliper_builder::blueprint::Source& source, size_t index, const nlohmann::json& step);
    static nlohmann::json remove(const caliper_builder::blueprint::Source& source, size_t index);

private:
    std::optional<std::vector<PaneShape>> shapes_;
    std::string transform_note_;
    size_t transform_note_step_ = 0;
};

}  // namespace caliper_host
