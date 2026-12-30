// Match demo rows and retain their selection and action requests.
// The screen checks availability and calls the demo launcher.
#pragma once

#include "app/shell/demo_workspace.h"

#include <cstddef>
#include <string>
#include <vector>

// The frame thread matches demos and holds requests until the end of the frame.
class LandingDemoModel {
public:
    // A built-in demo shown in Demos, with its non-blocking Python feature
    // readiness state.
    struct Entry {
        caliper_host::BuiltInDemo demo;
        bool checking = false;                      // background feature probe in flight
        std::vector<std::string> missing_features;  // missing Python features (e.g. "examples")
        std::string installing_feature;             // non-empty while installing a feature
        bool can_install = false;                   // in-app install is available for missing_features
        std::string install_note;                   // optional diagnostic from the last install
    };

    const std::vector<size_t>& rows() const { return demo_rows_; }
    const std::vector<std::string>& ids() const { return demo_row_ids_; }
    const std::string& selected() const { return selected_demo_; }
    void select(const std::string& id) { selected_demo_ = id; }
    void rebuild(const std::vector<Entry>& demos, const std::string& command);
    void keep_selection();
    // The result borrows a row from demos until the caller changes the list.
    const Entry* find_selected(const std::vector<Entry>& demos) const;

    void request_install(const std::string& feature) { pending_install_feature_ = feature; }
    void request_update(const std::string& id) { pending_demo_update_ = id; }
    void request_launch(const std::string& id) { pending_demo_launch_ = id; }
    std::string take_install();
    std::string take_update();
    std::string take_launch();

private:
    std::vector<size_t> demo_rows_;  // visible indices into the demo list, filtered
    std::vector<std::string> demo_row_ids_;  // visible built-in demo ids, in order
    std::string selected_demo_;      // built-in demo id of the selected demo row
    std::string pending_demo_update_;
    std::string pending_demo_launch_;      // ready built-in demo id to launch after frame
    std::string pending_install_feature_;  // missing Python feature id to install after frame
};
