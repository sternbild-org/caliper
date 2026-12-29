// A request ID routes a reply. Only the input and model state identify a reusable result.
#include "core/session/evaluation_index.h"

#include <core/session/evaluation_scope.h>

#include <cstring>
#include <tuple>

namespace caliper_builder {

bool EvaluationIndex::Key::operator<(const Key& other) const {
    const auto fields = [](const Key& key) {
        return std::tie(key.run, key.step, key.seed, key.input.outputs, key.input.expansion, key.input.tensor.shape());
    };
    if (fields(*this) != fields(other)) return fields(*this) < fields(other);
    const auto& a = input.tensor;
    const auto& b = other.input.tensor;
    if (a.dtype() != b.dtype()) return a.dtype() < b.dtype();
    // Equal shape and type imply equal byte counts. The source buffers can be unaligned.
    return a.nbytes() && std::memcmp(a.data(), b.data(), a.nbytes()) < 0;
}

void EvaluationIndex::insert(const std::string& run, const EvaluationInput& input, Seed seed,
                             const TensorData& frame) {
    const auto step = evaluation_frame_step(frame);
    if (!step || *step < 0 || !input.tensor.valid()) return;
    frames_.insert_or_assign(Key{run, *step, input, seed}, frame);
}

TensorData EvaluationIndex::find(const std::string& run, std::int64_t step, const EvaluationInput& input,
                                 Seed seed) const {
    if (!input.tensor.valid()) return {};
    const auto it = frames_.find({run, step, input, seed});
    return it == frames_.end() ? TensorData{} : it->second;
}

}  // namespace caliper_builder
