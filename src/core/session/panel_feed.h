// Fields of the UI piece and its sources inside panel.data. The session writes
// them and the WebAssembly controller reads them on the page thread.
#pragma once

#include <core/source_gate.h>

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <string>

namespace caliper_builder::panel_feed {

// A base64 group has four characters for up to three input bytes. Keep the
// existing browser payload budget even when the last group needs padding.
inline constexpr std::size_t kUiRawTensorBytesMax = 24u << 20;
inline constexpr std::size_t kMaxBase64Bytes = (kUiRawTensorBytesMax + 2) / 3 * 4;

inline constexpr char kId[] = "id";
inline constexpr char kPanelId[] = "panel_id";
inline constexpr char kTitle[] = "title";
inline constexpr char kPiece[] = "piece";
inline constexpr char kName[] = "name";
inline constexpr char kVersion[] = "version";
inline constexpr char kFrom[] = "from";
inline constexpr char kHash[] = "hash";
inline constexpr char kError[] = "error";
inline constexpr char kCode[] = "code";
inline constexpr char kMessage[] = "message";
inline constexpr char kLine[] = "line";
inline constexpr char kColumn[] = "column";
inline constexpr char kReview[] = "review";
inline constexpr char kRefused[] = "refused";
inline constexpr char kFrameMs[] = "frame_ms";
inline constexpr char kParams[] = "params";
inline constexpr char kResources[] = "resources";
inline constexpr char kSelections[] = "selections";

inline constexpr char kRawSources[] = "raw_sources";
inline constexpr char kDtype[] = "dtype";
inline constexpr char kShape[] = "shape";
inline constexpr char kBase64[] = "base64";
inline constexpr char kBoundSources[] = "bound_sources";
inline constexpr char kSource[] = "source";
inline constexpr char kSlot[] = "slot";
inline constexpr char kStep[] = "step";
inline constexpr char kState[] = "state";
inline constexpr char kReady[] = "ready";
inline constexpr char kPending[] = "pending";
inline constexpr char kUnavailable[] = "unavailable";
inline constexpr char kOnDemand[] = "on_demand";
inline constexpr char kNoHistory[] = "no_history";
inline constexpr char kEvaluationId[] = "evaluation_id";
inline constexpr char kParentEvaluation[] = "parent_evaluation";

inline nlohmann::json bound_source_json(const caliper::BoundSource& source) {
    using nlohmann::json;
    const char* state = source.state == caliper::SourceState::ready ? kReady :
                        source.state == caliper::SourceState::pending ? kPending : kUnavailable;
    json item = {{kSource, source.source}, {kSlot, source.slot}, {kState, state},
                 {kStep, source.step ? json(*source.step) : json(nullptr)},
                 {kOnDemand, source.on_demand}, {kNoHistory, source.no_history}};
    if (!source.evaluation_id.empty()) item[kEvaluationId] = source.evaluation_id;
    if (!source.parent_evaluation.empty()) item[kParentEvaluation] = source.parent_evaluation;
    return item;
}

// The standalone page also accepts a partial record. An unknown state makes
// the source unavailable. An absent or null step leaves the source untimed.
inline caliper::BoundSource read_bound_source(const nlohmann::json& item) {
    auto text = [&](const char* key) {
        const auto it = item.find(key);
        return it != item.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    auto flag = [&](const char* key) {
        const auto it = item.find(key);
        return it != item.end() && it->is_boolean() && it->get<bool>();
    };
    caliper::BoundSource source;
    source.source = text(kSource);
    source.slot = text(kSlot);
    const auto state = text(kState);
    source.state = state == kReady ? caliper::SourceState::ready :
                   state == kPending ? caliper::SourceState::pending : caliper::SourceState::unavailable;
    if (const auto step = item.find(kStep); step != item.end() && step->is_number_integer())
        source.step = step->get<std::int64_t>();
    source.on_demand = flag(kOnDemand);
    source.no_history = flag(kNoHistory);
    source.evaluation_id = text(kEvaluationId);
    source.parent_evaluation = text(kParentEvaluation);
    return source;
}

}  // namespace caliper_builder::panel_feed
