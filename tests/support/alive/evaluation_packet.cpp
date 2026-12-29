// The session and panel tests share the tensor format for evaluation replies.
#include "support/alive/evaluation_packet.h"

#include <nlohmann/json.hpp>

#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace alive_test {

caliper_builder::TensorData evaluation_packet(char id, std::int64_t step, bool single,
                                               std::initializer_list<const char*> roles) {
    nlohmann::json names = nlohmann::json::array();
    for (const char* role : roles) names.push_back({role, {1}});
    const auto header = nlohmann::json{{"format", "instrument_eval/1"}, {"id", std::string(32, id)},
        {"step", step}, {"single", single}, {"views", names}}.dump();
    std::vector<float> floats{static_cast<float>(header.size())};
    floats.insert(floats.end(), header.begin(), header.end());
    floats.resize(floats.size() + roles.size(), 1.0f);
    std::vector<std::uint8_t> bytes(floats.size() * sizeof(float));
    std::memcpy(bytes.data(), floats.data(), bytes.size());
    return caliper_builder::TensorData::from_bytes(
        caliper_builder::DType::f32, {1, static_cast<std::int64_t>(floats.size())}, std::move(bytes)).tensor;
}

}  // namespace alive_test
