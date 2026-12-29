// A generated input row owns one immutable schema for all reads of that entry.
#pragma once

#include "core/error.h"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>

namespace caliper_builder {

class InputSchema {
public:
    InputSchema(std::string entry, std::string code, std::string_view text);

    // A dotted path selects a property of the decoded document. An empty path
    // checks the document itself. A missing path is a fault in the declaration.
    Error check(std::string_view path, const nlohmann::json& value) const;

private:
    std::string entry_;
    std::string code_;
    nlohmann::json schema_;
    Error error_;
};

}  // namespace caliper_builder
