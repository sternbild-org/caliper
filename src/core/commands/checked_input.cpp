// Select the declared field and let the command validator locate the first fault.
#include "core/commands/checked_input.h"
#include "core/commands/schema.h"
#include "protocol/caliper_codes.gen.h"

#include <utility>

namespace caliper_builder {

InputSchema::InputSchema(std::string entry, std::string code, std::string_view text)
    : entry_(std::move(entry)), code_(std::move(code)),
      schema_(nlohmann::json::parse(text, nullptr, false)) {
    if (schema_.is_discarded())
        error_ = {caliper_codes::kCommandBadSchema, "The input schema is not valid JSON.", entry_};
    else
        error_ = check_command_schema(schema_);
}

Error InputSchema::check(std::string_view path, const nlohmann::json& value) const {
    if (error_) return error_;
    const auto* schema = &schema_;
    if (!path.empty()) {
        auto rest = path;
        for (;;) {
            const auto dot = rest.find('.');
            const std::string key(rest.substr(0, dot));
            const auto properties = schema->find("properties");
            if (key.empty() || properties == schema->end() || !properties->contains(key))
                return {caliper_codes::kCommandBadSchema, entry_ + " has no such field.", std::string(path)};
            schema = &properties->at(key);
            if (dot == std::string_view::npos) break;
            rest.remove_prefix(dot + 1);
        }
    }
    auto error = validate_command_value(*schema, value, path.empty() ? std::string_view(entry_) : path);
    if (error.code == caliper_codes::kCommandInvalidArgs) error.code = code_;
    return error;
}

}  // namespace caliper_builder
