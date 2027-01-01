// Keep the session selection, link input and attachment requests on the frame thread.
// The screen dispatches requests and reports the result. Only the short label goes to the status bar.
#pragma once

#include "app/pages/landing_navigation.h"
#include "app/shell/stream_attach.h"
#include "compute/live/discovery.h"

#include <functional>
#include <string>
#include <vector>

class LandingSessionModel {
public:
    const std::string& selected() const { return session_selected_; }
    bool needs_initial_selection() const { return select_first_; }
    int step(int row, int step, int count);
    bool scroll_requested() const { return scroll_to_session_; }
    // Return whether the last draw showed this same choice before the input.
    bool select(const std::vector<caliper_live::SessionEntry>& rows, int sel, int drawn);

    const std::string& input() const { return stream_link_; }
    bool input_active() const { return stream_link_active_; }
    void edit(std::string text, bool active);
    void request_link();
    void request_row(const caliper_live::SessionEntry& row, bool current, bool accepts_links,
                     LandingNavigation& navigation);
    std::string take_session();
    caliper_host::StreamAttachRequest take_stream();

    void set_attaching(const caliper_host::StreamAttachRequest& request, std::function<void()> cancel = {});
    const std::string& status() const { return attaching_; }
    bool cancel_row() const { return cancel_attach_ && attach_from_row_; }
    bool cancel_link() const { return cancel_attach_ && !attach_from_row_; }
    void cancel();

private:
    // Sessions: the selection is the session token, so a relist keeps it.
    std::string session_selected_;
    bool select_first_ = true;   // Only until the list has its first selection.
    bool selection_drawn_ = false;
    std::string pending_attach_;     // Enter / double-click: attach after the frame
    std::string stream_link_;        // the stream link typed or pasted under the list
    bool stream_link_active_ = false;   // the link field had the keys last frame
    bool attach_from_row_ = false;
    std::string attaching_;
    std::function<void()> cancel_attach_;
    caliper_host::StreamAttachRequest pending_stream_;
    bool scroll_to_session_ = false;
};
