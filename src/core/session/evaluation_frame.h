// An evaluation frame selects the visible tensor for each lane of a page.
#pragma once

#include <core/session/intervene_commands.h>
#include <core/session/page_snapshot.h>
#include <core/session/retained_evaluation.h>

namespace caliper_builder {

// The raw stream can advance before the model accepts an evaluation.
// Only the request that owns the reply can promote it to a displayed pair.
struct EvaluationFrame {
    struct Lane {
        std::shared_ptr<const EvaluationHistory> history;   // the frames share it until it changes
        TensorData served;
        EvaluationRoute route;

        TensorData visible() const {
            if (history->accepted) return history->selected;
            if (served.valid() || history->raw.empty()) return served;
            return history->raw.rbegin()->second;
        }
    };
    std::map<std::string, Lane> lanes;
    std::shared_ptr<const PageFrame> page;
    std::uint64_t epoch = 0;
};

}  // namespace caliper_builder
