// BuilderPieceList keeps the last valid workspace scan and its revision on the frame thread.
#pragma once

#include "app/builder/builder_port.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <future>
#include <optional>

namespace caliper_host {

class BuilderPieceList {
public:
    void invalidate() { dirty_ = true; }
    // Poll the workspace worker without a wait on the frame thread.
    std::optional<caliper_builder::Error> update(BuilderPort& port, std::uint64_t files);
    bool pending() const { return request_.has_value(); }
    const nlohmann::json& pieces() const { return pieces_; }
    std::uint64_t revision() const { return revision_; }

private:
    std::uint64_t files_ = ~std::uint64_t(0);
    bool dirty_ = true;
    std::optional<std::future<caliper_builder::CommandResult>> request_;
    nlohmann::json pieces_;
    std::uint64_t revision_ = 0;
};

}  // namespace caliper_host
