#pragma once

#include <string>

namespace caliper_host {

enum class StreamAttachIntent { Explicit, Managed, Demo };

struct StreamAttachRequest {
    std::string link;
    StreamAttachIntent intent = StreamAttachIntent::Explicit;
    // Only a list action puts Cancel at the row. The same link can also come from the field.
    bool from_row = false;

    // Use the navigation state when the attachment runs.
    bool keeps_page(bool on_blueprint, bool opening_blueprint) const {
        return intent == StreamAttachIntent::Demo ||
               (intent == StreamAttachIntent::Managed && (on_blueprint || opening_blueprint));
    }
};

}  // namespace caliper_host
