#pragma once
// The rows of a window over kept steps, for a page that reads the window again
// for each frame (steps_window.cpp).
//
// The step history gives a page the values that the page does not have
// (StepHistorySource::read_window()), and each of them becomes one row after
// the rows of the last read. A published tensor is a view of the rows. It
// stays as it is while the page adds more.
#include <cstdint>
#include <string>
#include <vector>

#include <core/loaders/tensor_ops.h>
#include <core/session/append_only.h>
#include <core/session/history.h>

namespace caliper_builder {

struct WindowRows {
    std::string reads;                        // the source and the transforms that the window was read with
    WindowPart has;                           // what the rows have of the kept values
    std::vector<TensorTransform> transforms;  // what makes a row of a kept value
    DType dtype = DType::f32;                 // of a row
    std::vector<std::int64_t> shape;
    std::uint64_t row_bytes = 0;
    AppendOnly<std::int64_t> steps;           // of each row
    AppendOnly<std::uint8_t> bytes;
};

}  // namespace caliper_builder
