// The session thread indexes accepted evaluation frames by their measured step.
#pragma once

#include <core/loaders/tensor.h>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace caliper_builder {

// The caller resolves source references and normalizes the input before lookup.
struct EvaluationInput {
    TensorData tensor;
    nlohmann::json expansion;
    std::vector<std::string> outputs;
};

class EvaluationIndex {
public:
    // Pass the actual seed, including zero. Only a declared deterministic evaluation omits it.
    using Seed = std::optional<std::uint64_t>;

    void insert(const std::string& run, const EvaluationInput& input, Seed seed, const TensorData& frame);
    // The returned frame shares immutable storage. An invalid tensor means no match.
    TensorData find(const std::string& run, std::int64_t step, const EvaluationInput& input, Seed seed) const;

private:
    struct Key {
        std::string run;
        std::int64_t step;
        EvaluationInput input;
        Seed seed;

        bool operator<(const Key& other) const;
    };
    std::map<Key, TensorData> frames_;
};

}  // namespace caliper_builder
