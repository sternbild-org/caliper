// A failed request leaves the sources from the last successful import in place.
#include "app/builder/builder_import.h"

#include "protocol/caliper_codes.gen.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <utility>

namespace caliper_host {

void BuilderImport::start(std::future<caliper_builder::CommandResult> reply) {
    request_ = std::move(reply);
}

std::optional<BuilderImport::Reply> BuilderImport::finish() {
    if (!request_ || request_->wait_for(std::chrono::seconds(0)) != std::future_status::ready) return std::nullopt;
    auto result = request_->get();
    request_.reset();
    if (!result.ok) return Reply{false, std::move(result.error)};

    fresh_.clear();
    loaders_.clear();
    for (const auto& loader : result.result().value("loaders", nlohmann::json::array())) {
        for (const auto& output : loader.value("outputs", nlohmann::json::array())) {
            if (!output.is_string()) continue;
            fresh_.push_back(output.get<std::string>());
            loaders_[fresh_.back()] = loader.value("id", std::string());
        }
    }
    refused_.clear();
    for (const auto& file : result.result().value("refused", nlohmann::json::array()))
        refused_.push_back({file.value("path", ""), file.value("code", caliper_codes::kLoaderRefused),
                            file.value("message", "")});
    if (refused_.empty()) return Reply{true, {}};
    const auto& first = refused_.front();
    return Reply{true, caliper_builder::Error(first.code, first.message, first.path)};
}

std::string BuilderImport::loader(const std::string& catalog) const {
    const auto it = loaders_.find(catalog);
    return it == loaders_.end() ? std::string() : it->second;
}

std::vector<std::string> BuilderImport::catalog(const std::string& loader) const {
    std::vector<std::string> ids;
    for (const auto& [id, name] : loaders_)
        if (name == loader) ids.push_back(id);
    return ids;
}

}  // namespace caliper_host
