// The panel renderer draws a panel or checks a blueprint on the caller's thread.
// The canvas owns the UI contexts. A failed draw returns its reason in the result.
#pragma once

#include "core/blueprint/blueprint.h"
#include "core/commands/registry.h"
#include "core/session/history.h"
#include "core/session/resolve.h"
#include "core/session/session.h"
#include "core/session/values.h"
#include "runtime/blueprint_runtime/blueprint_check_result.h"
#include "runtime/blueprint_runtime/blueprint_prepare.h"

#include <memory>
#include <string>
#include <vector>

namespace caliper_host {

class BlueprintOffscreen;

// A PNG image of one panel.
struct PanelPng {
    std::string error;    // empty on success
    std::string png;      // the encoded bytes
    int width = 0, height = 0;
    bool ok() const { return error.empty(); }
};

// What the app's SessionHost::render_panel() calls.
class PanelRenderer {
public:
    virtual ~PanelRenderer() = default;
    virtual PanelPng render_panel(const caliper_builder::blueprint::Blueprint& blueprint, const caliper_builder::PanelData& data,
                                  int width, int height) = 0;
};

// The renderer draws one panel with its title strip and frame on the full canvas.
// It encodes the last of three frames as PNG. A supplied canvas must outlive
// the renderer. Otherwise the renderer creates its own canvas on first use.
class OffscreenPanelRenderer : public PanelRenderer {
public:
    explicit OffscreenPanelRenderer(BlueprintOffscreen* canvas = nullptr, float text_scale = 1.0f, PrepareLimits limits = {});
    ~OffscreenPanelRenderer() override;
    PanelPng render_panel(const caliper_builder::blueprint::Blueprint& blueprint, const caliper_builder::PanelData& data, int width,
                          int height) override;
    // Collects PNGs and telemetry at each panel's layout size. Entity scenes settle
    // separately. Other panels use the heap sample intervals from ui_limits.h.
    // When `options.gestures` is non-empty, also runs isolated multi-panel gesture replay
    // with same-frame link verification without mutating the live session.
    BlueprintCheckResult check_blueprint(const caliper_builder::blueprint::Blueprint& blueprint,
                                         const std::vector<caliper_builder::PanelData>& panel_data, int width,
                                         int height,
                                         const caliper_builder::BlueprintCheckOptions& options = {});
    // The renderer borrows the session inputs until the next call to this
    // setter or its destruction. Null inputs select the defaults.
    void set_instrument_state(caliper_builder::ValueStore* values, caliper_builder::StepHistorySource* history,
                              caliper_builder::DataSources* sources = nullptr);
    // Optional workspace path used to resolve workspace UI pieces when the
    // global program workspace is not set.
    void set_workspace(std::string workspace);

private:
    BlueprintCheckResult check_blueprint_once(const caliper_builder::blueprint::Blueprint& blueprint,
        const std::vector<caliper_builder::PanelData>& panel_data, int width, int height,
        const caliper_builder::BlueprintCheckOptions& options);
    caliper_builder::ValueStore* values_ = nullptr;
    caliper_builder::StepHistorySource* history_ = nullptr;
    caliper_builder::DataSources* sources_ = nullptr;
    std::string workspace_;
    BlueprintOffscreen* shared_ = nullptr;
    float text_scale_;
    PrepareLimits limits_;
    std::unique_ptr<BlueprintOffscreen> own_;
};

// The result of panel.render from a PanelPng: {"png_base64", "width",
// "height"}, or panel.render_failed with the reason.
caliper_builder::CommandOutput panel_render_output(const PanelPng& png);

// Standard base64 with padding.
std::string blueprint_base64(const std::string& bytes);

}  // namespace caliper_host
