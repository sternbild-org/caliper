// BuilderProperties builds property edit plans and focus requests on the frame thread.
// The pane owns the document, submits the plan and applies focus after a reply.
#pragma once

#include "app/builder/builder_pane_edits.h"
#include "app/builder/builder_plan.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace caliper_host {

class BuilderProperties {
public:
    BuilderProperties(const caliper_builder::blueprint::Blueprint& open, const BuilderPort& port)
        : open_(open), port_(port) {}

    PanePlan rename_panel(const std::string& before, const std::string& id) const;
    PanePlan rename_source(const std::string& before, const std::string& id) const;
    PanePlan panel_patch(const std::string& id, nlohmann::json patch) const;
    PanePlan primitive(const caliper_builder::blueprint::Panel& panel, caliper_builder::blueprint::Primitive prim,
                       const std::map<std::string, PaneShape>& shapes) const;
    PanePlan title(const std::string& title) const;
    PanePlan description(const std::string& description) const;
    PanePlan remove_panel(const std::string& id) const;
    PanePlan remove_source(const caliper_builder::blueprint::Source& source) const;
    PanePlan lock(bool locked) const;
    std::optional<PanePlan> ratio(const std::string& path, double ratio) const;

private:
    PanePlan plan_blueprint_text(const caliper_builder::blueprint::Blueprint& blueprint) const;
    PanePlan simulate(std::vector<caliper_builder::CommandInvocation> commands) const;

    const caliper_builder::blueprint::Blueprint& open_;
    const BuilderPort& port_;
};

}  // namespace caliper_host
