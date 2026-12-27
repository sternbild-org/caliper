// A data probe makes a panel fixture without a write to the live source.
#include "runtime/blueprint_runtime/blueprint_probe_data.h"

#include "core/loaders/tensor.h"
#include "runtime/interface_engine/ui_limits.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <numeric>
#include <utility>

namespace caliper_host {

// Use resolved slots, so probes exercise the same source adapters as live data.
// Storage is new: a probe must never alter a tensor held by the live session.
caliper_builder::PanelData probe_data(caliper_builder::PanelData data, std::string_view fixture) {
    auto probe_slot = [&](caliper_builder::SlotData& slot) {
        using Slot = caliper_builder::SlotData;
        slot.truncated = fixture == "oversized";
        ++slot.generation;
        if (slot.kind == Slot::Kind::tensor) {
            auto shape = slot.tensor.shape();
            if (shape.empty()) shape = {1};
            const auto row_width = std::accumulate(shape.begin() + 1, shape.end(), std::int64_t(1),
                                                  std::multiplies<std::int64_t>());
            if (fixture == "empty") shape[0] = 0;
            if (fixture == "oversized") {
                // Model an oversized source after truncation at the script-copy
                // limit. Keep complete rows and expose the truncation flag.
                if (row_width <= 0 || row_width > static_cast<std::int64_t>(caliper_ui::limits::kTensorValuesMax))
                    shape = {static_cast<std::int64_t>(caliper_ui::limits::kTensorValuesMax)};
                else shape[0] = static_cast<std::int64_t>(caliper_ui::limits::kTensorValuesMax) / row_width;
            }
            auto allocated = caliper_builder::TensorData::allocate(caliper_builder::DType::f32, shape);
            if (allocated.error) { data.error = allocated.error; return; }
            auto* values = reinterpret_cast<float*>(allocated.tensor.mutable_data());
            const float value = fixture == "nan" ? std::numeric_limits<float>::quiet_NaN() : 1.0f;
            if (values) std::fill_n(values, allocated.tensor.numel(), value);
            slot.tensor = std::move(allocated.tensor);
        } else {
            if (fixture == "empty") slot.values = nlohmann::json::array();
            else {
                // Tabular readers use the truncation bit for an oversized source.
                for (auto& row : slot.values) {
                    if (row.is_array()) {
                        for (auto& value : row)
                            if (value.is_number()) value = fixture == "nan" ? nlohmann::json(std::numeric_limits<double>::quiet_NaN()) : nlohmann::json(1);
                    } else if (row.is_number()) row = fixture == "nan" ? nlohmann::json(std::numeric_limits<double>::quiet_NaN()) : nlohmann::json(1);
                }
            }
        }
    };
    data.error = {};
    for (auto& slot : data.slots) probe_slot(slot);
    for (auto& entity : data.entities) {
        entity.error = {};
        for (auto& slot : entity.slots) probe_slot(slot);
    }
    ++data.generation;
    return data;
}

}  // namespace caliper_host
