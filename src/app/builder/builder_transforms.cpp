// A clamp note names the step that changed and the range of its input.
#include "app/builder/builder_transforms.h"

#include <algorithm>
#include <utility>

namespace caliper_host {

namespace blueprint = caliper_builder::blueprint;
using nlohmann::json;

namespace {

json transform_json(const blueprint::Transform& t) {
    json j = {{"op", blueprint::to_string(t.op)}};
    if (!t.axis.empty()) {
        if (t.axis_list || t.axis.size() > 1) j["axis"] = t.axis;
        else j["axis"] = t.axis.front();
    }
    if (t.index) j["index"] = *t.index;
    if (t.start) j["start"] = *t.start;
    if (t.stop) j["stop"] = *t.stop;
    if (t.step) j["step"] = *t.step;
    if (t.fn) j["fn"] = *t.fn;
    if (t.keepdims) j["keepdims"] = *t.keepdims;
    if (t.mode) j["mode"] = *t.mode;
    return j;
}

// The size of a step's axis on its input, or -1 when not known.
int64_t axis_size(const std::vector<PaneShape>& shapes, size_t index, int64_t axis) {
    if (index >= shapes.size() || !shapes[index].known || shapes[index].tabular) return -1;
    const auto rank = (int64_t)shapes[index].dims.size();
    if (axis < -rank || axis >= rank) return -1;
    return shapes[index].dims[(size_t)(axis < 0 ? axis + rank : axis)];
}

}  // namespace

const std::vector<PaneShape>& BuilderTransforms::shapes(const blueprint::Blueprint* open, const blueprint::Source* s,
                                                       const PaneSource* row, const BuilderPort& port) {
    if (shapes_) return *shapes_;
    std::vector<PaneShape> out;
    if (s) {
        out = pane_transform_shapes(*open, s->id, port.resolver());
        if (s->catalog) pane_name_dims(out, s->transforms, port.dim_names(*s->catalog));
    } else if (row) {
        out.push_back(row->shape);
    }
    shapes_ = std::move(out);
    return *shapes_;
}

std::vector<std::string> BuilderTransforms::axes(const std::vector<PaneShape>& shapes, size_t index) {
    std::vector<std::string> out;
    if (index >= shapes.size() || !shapes[index].known || shapes[index].tabular) return out;
    const PaneShape& in = shapes[index];
    for (size_t a = 0; a < in.dims.size(); ++a)
        out.push_back(pane_axis_text((int64_t)a, in.dims[a], a < in.names.size() ? in.names[a] : std::string()));
    return out;
}

std::vector<int64_t> BuilderTransforms::chosen(const blueprint::Transform& t, int64_t rank) {
    std::vector<int64_t> out;
    if (t.axis.empty()) return out;
    // A slice names one axis; a reduce every axis of its list.
    const size_t n = t.op == blueprint::TransformOp::reduce ? t.axis.size() : 1;
    for (size_t k = 0; k < n; ++k) out.push_back(t.axis[k] < 0 && rank > 0 ? t.axis[k] + rank : t.axis[k]);
    return out;
}

std::string BuilderTransforms::range(const std::vector<PaneShape>& shapes, size_t index, int64_t axis) {
    return pane_index_range(axis_size(shapes, index, axis));
}

bool BuilderTransforms::set_index(const blueprint::Transform& step, const std::vector<PaneShape>& shapes,
                                  size_t index, int64_t value, const Apply& apply) {
    const int64_t axis = step.axis.empty() ? 0 : step.axis.front();
    const int64_t size = axis_size(shapes, index, axis);
    bool clamped = false;
    const int64_t kept = pane_clamp_index(value, size, &clamped);
    json t = transform_json(step);
    t["index"] = kept;
    t.erase("start");
    t.erase("stop");
    t.erase("step");
    if (!apply(t)) return false;
    if (clamped) {
        transform_note_ = std::to_string(value) + " is outside " + pane_index_range(size);
        transform_note_step_ = index;
    }
    return true;
}

bool BuilderTransforms::set_axis(const blueprint::Transform& was, const std::vector<PaneShape>& shapes,
                                 size_t index, int64_t axis, const Apply& apply) {
    json t = transform_json(was);
    if (was.op == blueprint::TransformOp::reduce) {
        // A reduce's axes are a list: the click adds the axis or takes it
        // out, and the last one stays, since a reduce over none is not one.
        const auto rank = (int64_t)BuilderTransforms::axes(shapes, index).size();
        auto axes = chosen(was, rank);
        const int64_t a = axis < 0 && rank > 0 ? axis + rank : axis;
        const auto it = std::find(axes.begin(), axes.end(), a);
        if (it != axes.end() && axes.size() == 1) return true;
        if (it != axes.end()) axes.erase(it);
        else axes.insert(std::upper_bound(axes.begin(), axes.end(), a), a);
        t["axis"] = axes.size() == 1 ? json(axes.front()) : json(axes);
        return apply(t);
    }
    t["axis"] = axis;
    bool clamped = false;
    int64_t asked = 0;
    const int64_t size = axis_size(shapes, index, axis);
    if (was.op == blueprint::TransformOp::slice && was.index) {
        asked = *was.index;
        t["index"] = pane_clamp_index(asked, size, &clamped);
    }
    if (!apply(t)) return false;
    if (clamped) {
        transform_note_ = std::to_string(asked) + " is outside " + pane_index_range(size);
        transform_note_step_ = index;
    }
    return true;
}

json BuilderTransforms::append(const blueprint::Source& source, const json& step) {
    json all = json::array();
    for (const auto& x : source.transforms) all.push_back(transform_json(x));
    all.push_back(step);
    return all;
}

json BuilderTransforms::replace(const blueprint::Source& source, size_t index, const json& step) {
    json all = json::array();
    for (size_t i = 0; i < source.transforms.size(); ++i)
        all.push_back(i == index ? step : transform_json(source.transforms[i]));
    return all;
}

json BuilderTransforms::remove(const blueprint::Source& source, size_t index) {
    json all = json::array();
    for (size_t i = 0; i < source.transforms.size(); ++i)
        if (i != index) all.push_back(transform_json(source.transforms[i]));
    return all;
}

}  // namespace caliper_host
