#pragma once

#include "protocol/limits.gen.h"
#include <cstddef>
#include <cstdint>

namespace caliper_ui {
namespace limits {

inline constexpr std::size_t kSourceBytesMax = caliper_limits::kPieceUiSourceMax;
inline constexpr std::size_t kMemoryBytesMax = caliper_limits::kPieceUiMemoryBytesMax;
inline constexpr std::size_t kFrameHostBytesMax = caliper_limits::kPieceUiFrameHostBytesMax;
inline constexpr double kFrameMsDefault = caliper_limits::kPieceUiFrameMsDefault.count();
inline constexpr double kFrameMsMax = caliper_limits::kPieceUiFrameMsMax.count();
inline constexpr double kQualityFrameMs = caliper_limits::kPieceUiFrameMsMax.count();
inline constexpr std::size_t kPlotPointsMax = caliper_limits::kPieceUiPlotPointsMax;
inline constexpr std::size_t kCanvasPrimitivesMax = caliper_limits::kPieceUiCanvasPrimitivesMax;
inline constexpr std::size_t kCommandsPerFrameMax = caliper_limits::kPieceUiCommandsPerFrameMax;
inline constexpr std::size_t kInputTextBytesMax = caliper_limits::kPieceUiInputTextBytesMax;
inline constexpr std::size_t kTableColumnsMax = caliper_limits::kPieceUiTableColumnsMax;
inline constexpr std::size_t kChoiceItemsMax = caliper_limits::kPieceUiChoiceItemsMax;
inline constexpr std::size_t kTensorValuesMax = caliper_limits::kPieceUiTensorValuesMax;
inline constexpr std::size_t kTableRowsMax = caliper_limits::kPieceUiTableRowsMax;
inline constexpr std::size_t kResourceElementsMax = caliper_limits::kPieceUiResourceElementsMax;
inline constexpr std::size_t kPickMaskBytesMax = caliper_limits::kPieceUiPickMaskBytesMax;
inline constexpr std::size_t kCmdArrayValuesMax = caliper_limits::kPieceUiCmdArrayValuesMax;
inline constexpr std::size_t kCmdBufferBytesMax = caliper_limits::kPieceUiCmdBufferBytesMax;
inline constexpr std::size_t kSceneViewsMax = caliper_limits::kPieceUiSceneViewsMax;
inline constexpr std::size_t kAnimChannelsMax = caliper_limits::kPieceUiAnimChannelsMax;
inline constexpr std::size_t kAreaDepthMax = caliper_limits::kPieceUiAreaDepthMax;
inline constexpr std::size_t kSourceTextureSideMax = caliper_limits::kPieceUiSourceTextureSideMax;
inline constexpr std::size_t kSourceTextureTexelsMax = caliper_limits::kPieceUiSourceTextureTexelsMax;
inline constexpr std::size_t kSourceScenePointsMax = caliper_limits::kPieceUiSourceScenePointsMax;
inline constexpr std::size_t kGestureLassoVerticesMax = caliper_limits::kPieceUiGestureLassoVerticesMax;

// Static UI lint thresholds (docs/agents/instrument-design.md).
inline constexpr double kLintTextSizeMinPx = caliper_limits::kPieceUiLintTextSizeMinPx;
inline constexpr std::size_t kLintUnconditionalPlotsMax = caliper_limits::kPieceUiLintUnconditionalPlotsMax;
inline constexpr std::size_t kLintRunMutationCmdsMax = caliper_limits::kPieceUiLintRunMutationCmdsMax;
inline constexpr std::size_t kLintFadersWithoutViewMax = caliper_limits::kPieceUiLintFadersWithoutViewMax;
inline constexpr std::size_t kLintBakedNumericLiteralsMax = caliper_limits::kPieceUiLintBakedNumericLiteralsMax;

// Rendered UI layout lint thresholds (docs/agents/instrument-design.md).
inline constexpr double kLintTextClipTolerancePx = caliper_limits::kPieceUiLintTextClipTolerancePx;
inline constexpr double kLintTextOverlapRatioMin = caliper_limits::kPieceUiLintTextOverlapRatioMin;
// Warmup matches the exemplar soak. The sample window is a bounded check,
// not a proof that every possible long-term allocation pattern is bounded.
inline constexpr int kLintHeapSampleFrames = caliper_limits::kPieceUiLintHeapSampleFrames;
inline constexpr int kLintHeapSamples = caliper_limits::kPieceUiLintHeapSamples;
inline constexpr std::size_t kLintHeapDriftBytes = caliper_limits::kPieceUiLintHeapDriftBytes;

}  // namespace limits

// Shared remaining display-frame wait budget across live UI panels drawn in one frame.
struct UiLiveFrameBudget {
    double remaining_ms = limits::kQualityFrameMs;
};

}  // namespace caliper_ui
