// BuilderInspector draws the properties of the current selection and owns the prompt hooks.
// The frame thread supplies the pane, fields and item rectangles for one draw pass.
#pragma once

#include "app/builder/builder_pane_edits.h"
#include "app/builder/builder_pane_layout.h"

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace caliper_host {

class BuilderPane;
class BuilderItems;
class BuilderFields;
class BlueprintRuntime;
struct BlueprintLook;

class BuilderInspector {
public:
    struct WidgetHooks {
        std::function<void(const std::string& loader, const std::vector<std::string>& catalog,
                           const std::string& anchor)> open_file;
        // A property of a panel (`panel` set) or of a blueprint source (`source` set).
        std::function<void(const std::string& panel, const std::string& source, const std::string& path)> open_property;
        std::function<float(const std::string& anchor, float width)> height;   // 0: not open there
        std::function<void(const std::string& anchor, const BlueprintRect& rect)> draw;
    };

    void set_hooks(WidgetHooks hooks) { widget_ = std::move(hooks); }
    const WidgetHooks& hooks() const { return widget_; }
    void widget_under(const std::string& anchor, float x, float w) const;
    void draw(const BlueprintRect& rect, BuilderPane& pane, BlueprintRuntime& runtime, const BlueprintLook& look,
              const BuilderPaneMetrics& metrics, BuilderItems& items, BuilderFields& fields,
              const std::map<std::string, PaneShape>& shapes);

private:
    struct View;
    WidgetHooks widget_;
    std::string popup_;   // The binding row whose choices are open.
};

}  // namespace caliper_host
