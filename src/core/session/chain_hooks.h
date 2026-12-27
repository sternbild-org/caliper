#pragma once
// caliper_builder: the hooks of a source chain for references, kept steps
// and operators (design/instrument-interface.md).
//
// resolve.cpp resolves a panel's slots through the chain of each source and
// calls these hooks: it replaces the references of each step with their
// values before the step runs, adds the values that the chain reads to its
// cache key, and hands the steps `window`, `surface` and `path` to their
// owners. Each hook is defined in the file named beside it.
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <core/error.h>
#include <core/loaders/tensor.h>
#include <core/loaders/tensor_ops.h>
#include <core/blueprint/blueprint.h>

namespace caliper_builder {

class ValueStore;   // values.h
class StepHistory;        // history.h
class StepHistorySource;  // history.h
struct WindowRows;        // window_rows.h

// What the hooks read. A null store gives each reference its default, and a
// null history keeps no steps.
struct ChainContext {
    const ValueStore* values = nullptr;
    const StepHistorySource* history = nullptr;
    std::int64_t cursor_step = 0;
    bool cursor_live = true;
    // The rows of the windows that a page reads for each frame, by the source that it binds. Without them, a read
    // makes all rows.
    std::map<std::string, WindowRows>* windows = nullptr;
};

// The source id selected by a slot or entity reference.
Error reference_binding(const blueprint::Reference& ref, const ChainContext* ctx, std::string* out);

// The named arrays of geometry that an operator gives: "height", "x", "y"
// for `surface`, "positions" and "values" for `path`.
using GeometryArrays = std::map<std::string, TensorData>;

// references.cpp: `step` with each reference replaced by the literal it
// reads now. resolve.waiting when a reference has no value and no default.
Error substitute_references(const blueprint::Transform& step, const ChainContext& ctx, blueprint::Transform* out);

// references.cpp: the values that the references of the chain's steps read
// now, as text for the chain's cache key; empty when the chain reads none.
std::string references_key(const std::vector<const blueprint::Source*>& chain, const ChainContext& ctx);

// steps_window.cpp: the step `window` of `source`, which stacks the kept
// steps of the source that `from` names into a tensor (W, ...) and gives the
// step of each row in `steps` (W). `after` has the steps that come next in
// the chain. The first `applied` of them read each row alone. The window gives
// the result of these, thus they too run on the new rows only.
Error apply_window(const blueprint::Transform& step, const blueprint::Source& source, const ChainContext& ctx,
                   const std::vector<TensorTransform>& after, WindowRows& rows, TensorData* out, TensorData* steps,
                   std::size_t* applied);

// operator_steps.cpp: an operator step in the app, through its CPU
// reference (operators.h).
Error apply_operator(const blueprint::Transform& step, const TensorData& input, const TensorData* row_steps,
                     GeometryArrays* out);

// operator_steps.cpp: whether step `index` of `source` runs in the script:
// the first step of a source whose root is a live tensor, when it is an
// operator.
bool operator_runs_in_script(const blueprint::Blueprint& blueprint, const blueprint::Source& source, std::size_t index);

}  // namespace caliper_builder
