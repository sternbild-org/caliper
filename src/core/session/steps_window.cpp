// The step `window` over kept steps (chain_hooks.h,
// design/instrument-interface.md, Window Step). It stacks the values that
// the history keeps for the source that `from` names, oldest first, and
// never holds a step after the cursor.
//
// A page keeps the rows of its last read (window_rows.h). The history gives
// the values that the rows do not have, thus a new step adds one row and the
// other rows stay where they are.
#include "protocol/caliper_codes.gen.h"

#include <core/session/chain_hooks.h>

#include <core/session/resolve.h>
#include <core/session/window_rows.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <optional>

namespace caliper_builder {

namespace {

// `transform` for one row of a stack of rank `rank`, or nothing when it reads or moves other rows.
std::optional<TensorTransform> row_transform(TensorTransform transform, std::size_t rank) {
    if (transform.axes.empty()) return std::nullopt;
    for (std::int64_t& axis : transform.axes) {
        if (axis == 0 || axis + static_cast<std::int64_t>(rank) == 0) return std::nullopt;
        if (axis > 0) --axis;
    }
    return transform;
}

// Starts the rows of `count` values like `value`. The steps in `after` that read each row alone run on its way in,
// up to the first one that the stack refuses: the chain then gives that refusal.
Error start_rows(const TensorData& value, std::size_t count, const std::vector<TensorTransform>& after, WindowRows& rows) {
    std::vector<std::int64_t> stack{static_cast<std::int64_t>(count)};
    stack.insert(stack.end(), value.shape().begin(), value.shape().end());
    if (Error err = check_shape(stack, value.dtype(), nullptr, nullptr)) return err;
    rows.has.shape = value.shape();
    rows.has.dtype = rows.dtype = value.dtype();
    for (const TensorTransform& transform : after) {
        std::vector<std::int64_t> shape;
        DType dtype = DType::f32;
        const auto of_row = row_transform(transform, stack.size());
        if (!of_row || transform_result_shape(stack, rows.dtype, transform, &shape, &dtype)) break;
        rows.transforms.push_back(*of_row);
        rows.dtype = dtype;
        stack = std::move(shape);
    }
    rows.shape.assign(stack.begin() + 1, stack.end());
    return check_shape(rows.shape, rows.dtype, nullptr, &rows.row_bytes);
}

// Puts the new values after the rows that stay.
Error add_rows(const WindowRead& read, const std::string& kept_by, const std::string& where, WindowRows& rows) {
    const std::size_t count = read.values.size(), one = static_cast<std::size_t>(rows.row_bytes);
    const std::int64_t* const steps = rows.steps.data();
    const auto at = static_cast<std::size_t>(
        (read.from ? std::lower_bound(steps, steps + rows.steps.size(), *read.from) : steps + rows.steps.size()) - steps);
    std::unique_ptr<std::int64_t[]> row_steps(new std::int64_t[count]);
    std::unique_ptr<std::uint8_t[]> bytes(new std::uint8_t[count * one]);
    for (std::size_t i = 0; i < count; ++i) {
        const TensorData& value = read.values[i].second;
        if (value.shape() != rows.has.shape || value.dtype() != rows.has.dtype)
            return Error(caliper_codes::kResolveShape,
                         "The kept steps of " + kept_by + " changed shape inside the window.", where);
        TensorResult row = apply_transforms(value, rows.transforms);
        if (row.error) return row.error;
        if (one) std::memcpy(bytes.get() + i * one, row.tensor.data(), one);
        row_steps[i] = read.values[i].first;
    }
    rows.steps.replace_from(at, std::move(row_steps), count);
    rows.bytes.replace_from(at * one, std::move(bytes), count * one);
    const auto gone = static_cast<std::size_t>(
        std::lower_bound(rows.steps.data(), rows.steps.data() + rows.steps.size(), read.first) - rows.steps.data());
    rows.steps.drop_front(gone);
    rows.bytes.drop_front(gone * one);
    rows.has.mark = read.mark;
    rows.has.mark.newest = rows.steps.data()[rows.steps.size() - 1];
    rows.has.first = read.first;
    return {};
}

}  // namespace

Error apply_window(const blueprint::Transform& step, const blueprint::Source& source, const ChainContext& ctx,
                   const std::vector<TensorTransform>& after, WindowRows& rows, TensorData* out, TensorData* steps,
                   std::size_t* applied) {
    const std::string where = "source " + source.id;
    if (!source.from)
        return Error(caliper_codes::kResolveUnknownSource,
                     "The step window reads the source that `from` names, and " + source.id + " has no `from`.", where);
    const std::string& kept_by = *source.from;
    if (!ctx.history)
        return Error(caliper_codes::kResolveUnavailable,
                     "The app keeps no steps here, so the window over " + kept_by + " has no values.", where);
    // substitute_references() keeps a reference's value in this range; a
    // step made elsewhere is checked here again, before the read.
    if (step.steps && (*step.steps < 1 || *step.steps > blueprint::limits::kHistorySteps))
        return Error(caliper_codes::kResolveOutOfRange,
                     "steps is " + std::to_string(*step.steps) + "; it is a whole number from 1 to " +
                         std::to_string(blueprint::limits::kHistorySteps) + ".",
                     where);
    // The window never holds a step after the cursor. The caller read the cursor one time, because the history can
    // receive a newer step at any time.
    const std::int64_t cursor = ctx.cursor_step;
    const std::int64_t lo = step.start.value_or(std::numeric_limits<std::int64_t>::min());
    const std::int64_t hi = step.stop ? std::min(*step.stop, cursor) : cursor;
    const std::size_t most = step.steps ? static_cast<std::size_t>(*step.steps) : std::numeric_limits<std::size_t>::max();
    std::string reads = kept_by;
    for (const TensorTransform& transform : after) reads += "\n" + transform_to_json(transform).dump();
    const WindowRead read = ctx.history->read_window(kept_by, lo, hi, most, rows.reads == reads ? &rows.has : nullptr);
    // After an error, the next read gets all values.
    WindowRows now = read.all || !read.count ? WindowRows() : std::move(rows);
    rows = WindowRows();
    if (!read.count)
        return Error(caliper_codes::kResolveUnavailable,
                     "The source " + kept_by + " keeps no step in the window yet (up to step " + std::to_string(hi) +
                         ").",
                     where);
    now.reads = std::move(reads);
    const std::uint64_t limit = ResolveLimits{}.max_tensor_bytes;
    try {
        if (read.all)
            if (Error err = start_rows(read.values.front().second, read.count, after, now)) return err;
        if (now.row_bytes != 0 && read.count > limit / now.row_bytes)
            return Error(caliper_codes::kResolveTooLarge,
                         "The window over " + kept_by + " would make a tensor of " +
                             std::to_string(now.row_bytes * read.count) + " bytes, past the limit of " +
                             std::to_string(limit) + ".",
                         where);
        if (Error err = add_rows(read, kept_by, where, now)) return err;
    } catch (const std::bad_alloc&) {
        return Error(caliper_codes::kTensorTooLarge, "Memory for the tensor could not be allocated.");
    }
    const auto count = static_cast<std::int64_t>(read.count);
    std::vector<std::int64_t> shape{count};
    shape.insert(shape.end(), now.shape.begin(), now.shape.end());
    TensorResult stack = TensorData::share(now.bytes.block(), now.bytes.data(), now.dtype, std::move(shape));
    if (stack.error) return stack.error;
    TensorResult row_steps = TensorData::share(
        now.steps.block(), reinterpret_cast<const std::uint8_t*>(now.steps.data()), DType::i64, {count});
    if (row_steps.error) return row_steps.error;
    *out = std::move(stack.tensor);
    if (steps) *steps = std::move(row_steps.tensor);
    *applied = now.transforms.size();
    rows = std::move(now);
    return {};
}

}  // namespace caliper_builder
