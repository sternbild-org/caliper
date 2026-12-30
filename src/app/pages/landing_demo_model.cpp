#include "app/pages/landing_demo_model.h"

#include "app/pages/demo_feature_guidance.h"
#include "app/pages/landing_filter.h"
#include "app/shell/demo_workspace.h"

#include <algorithm>
#include <utility>

using caliper_host::BuiltInDemo;
using caliper_host::join_demo_fields;
using caliper_host::matches_filter_terms;
using caliper_host::split_filter_terms;

void LandingDemoModel::rebuild(const std::vector<Entry>& demos, const std::string& command) {
    const std::vector<std::string> terms = split_filter_terms(command);
    demo_rows_.clear();
    demo_row_ids_.clear();
    for (size_t i = 0; i < demos.size(); ++i) {
        const BuiltInDemo& d = demos[i].demo;
        if (!terms.empty()) {
            const std::string fields = d.title + '\n' + d.id + '\n' + d.summary + '\n' +
                                       join_demo_fields(d.part_names, " ");
            if (!matches_filter_terms(terms, fields)) continue;
        }
        demo_rows_.push_back(i);
        demo_row_ids_.push_back(d.id);
    }
}

void LandingDemoModel::keep_selection() {
    if (std::find(demo_row_ids_.begin(), demo_row_ids_.end(), selected_demo_) == demo_row_ids_.end())
        selected_demo_ = demo_row_ids_.empty() ? std::string() : demo_row_ids_.front();
}

const LandingDemoModel::Entry* LandingDemoModel::find_selected(const std::vector<Entry>& demos) const {
    if (selected_demo_.empty()) return nullptr;
    for (const Entry& entry : demos) {
        if (entry.demo.id == selected_demo_) return &entry;
    }
    return nullptr;
}

std::string LandingDemoModel::take_install() {
    return std::exchange(pending_install_feature_, {});
}

std::string LandingDemoModel::take_update() {
    return std::exchange(pending_demo_update_, {});
}

std::string LandingDemoModel::take_launch() {
    return std::exchange(pending_demo_launch_, {});
}
