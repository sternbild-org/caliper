// The replay matches changes in linked inputs to the panels and areas that read them.
#pragma once

#include "core/blueprint/blueprint.h"
#include "core/session/history.h"
#include "core/session/values.h"
#include "runtime/interface_engine/ui_piece_check.h"

#include <cstdint>
#include <map>
#include <set>
#include <string>

namespace caliper_host {

struct PanelLinkDeps {
    std::set<caliper_builder::InputKey> inputs;
    std::set<std::string> hover_key_spaces;
    std::set<std::string> selection_key_spaces;
    std::set<std::string> hover_panels;
    bool reads_any_hover = false;
    bool reads_any_selection = false;
    bool reads_cursor = false;
};

std::set<caliper_builder::InputKey> diff_mutated_inputs(
    const std::map<caliper_builder::InputKey, std::uint64_t>& before_ver,
    const std::map<caliper_builder::InputKey, std::uint64_t>& after_ver,
    const caliper_builder::CursorState& before_cur,
    const caliper_builder::CursorState& after_cur);
std::string format_mutated_keys(const std::set<caliper_builder::InputKey>& keys,
                                const std::set<std::string>& spaces = {});

std::map<std::string, PanelLinkDeps> collect_panel_link_deps(
    const caliper_builder::blueprint::Blueprint& bp, const std::string& workspace,
    std::map<std::string, std::map<std::string, caliper_ui::UiLinkReads>>& area_reads);
PanelLinkDeps area_link_deps(const caliper_builder::blueprint::Blueprint& bp, const std::string& panel_id,
                             const caliper_ui::UiLinkReads& reads);
bool panel_depends_on_mutated(const PanelLinkDeps& deps,
                              const std::set<caliper_builder::InputKey>& mutated,
                              const std::set<std::string>& mutated_hover_spaces,
                              const std::set<std::string>& mutated_selection_spaces,
                              const std::set<std::string>& frame_writers);

}  // namespace caliper_host
