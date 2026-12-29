// Step history retains accepted pairs of evaluation results and scores for a live display or a cursor position.
#pragma once

#include <core/session/history.h>

namespace caliper_builder {

struct EvaluationHistory;

// The native pair owner validates packed frames outside the history lock.
// A scores ring with an empty list still requires a receipt for every new pair.
struct AcceptedEvaluations {
    struct Lane {
        std::string catalog;
        std::size_t depth = 0;
        // Only a combined publication needs the occlusion role.
        std::size_t occlusion_depth = 0;
        std::size_t combined_depth() const {
            return occlusion_depth && occlusion_depth < depth ? occlusion_depth : depth;
        }
        bool operator==(const Lane& other) const {
            return catalog == other.catalog && depth == other.depth && occlusion_depth == other.occlusion_depth;
        }
    };
    struct Record {
        std::int64_t full_step, scores_step;
        std::string full_id, scores_id;
        TensorData full, scores;
        // Combined roles share one publication and one raw retention limit.
        bool combined() const { return full_id == scores_id; }
    };
    Lane full, scores;
    std::vector<Record> records;

    void replace(Record record);
    const Record* at(std::int64_t cursor) const;

    struct Selection {
        std::string full, scores;
        std::optional<Record> pair;
    };
    // The controller owns the immutable live snapshot. It can differ from
    // the newest retained step after Clear or an unstamped result.
    using Live = std::shared_ptr<const Selection>;
    std::weak_ptr<const Selection> live{};
    // The controller claimed the sources and showed no pair, for example after Clear. The controller ends when
    // another instrument opens or a new model connects. Without this fact, a reader then takes the newest packet
    // of the model, which can be the removed drawing.
    bool shows_none = false;
    void show(const Live& current) {
        live = current;
        shows_none = current && !current->pair;
    }

    bool claim(StepHistorySource& history, const std::string& run, const Live& current);
    void accept(StepHistorySource& history, const std::string& run, Record record,
                const Live& current, bool stamped) const;

    // Read both the raw ring and the decisions that govern it under one lock. The frames share
    // the part until an evaluation, a pair or the live selection changes.
    static std::shared_ptr<const EvaluationHistory> snapshot(const StepHistory& history, const std::string& catalog);

    // No selection means that this catalog still uses raw history.
    static std::optional<Selection> select(const StepHistorySource& history, const std::string& catalog,
                                           std::optional<std::int64_t> cursor);
};

struct EvaluationHistory {
    bool can_claim = false;
    KeptValues<TensorData> raw;
    std::shared_ptr<const AcceptedEvaluations> accepted;
    TensorData selected;
};

// A claim precedes the first request. A completed pair follows the installation
// of every panel of the group. Both changes belong to the same run and epoch.
struct EvaluationChange {
    std::uint64_t epoch;
    std::string run;
    AcceptedEvaluations lanes;
    AcceptedEvaluations::Live current;
    std::optional<AcceptedEvaluations::Record> record;
    bool stamped = false;

    void apply(StepHistory& history) {
        if (history.epoch() != epoch) return;
        if (record) lanes.accept(history, run, std::move(*record), current, stamped);
        else lanes.claim(history, run, current);
    }
};

}  // namespace caliper_builder
