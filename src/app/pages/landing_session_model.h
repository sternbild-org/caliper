// Keep the session selection, link input and attachment requests on the frame thread.
// The screen dispatches requests and reports the result. Only the short label goes to the status bar.
#pragma once

#include "app/pages/landing_navigation.h"
#include "compute/live/discovery.h"

#include <functional>
#include <string>
#include <vector>

class LandingSessionModel {
public:
    const std::string& selected() const { return session_selected_; }
    int step(int row, int step, int count);
    bool scroll_requested() const { return scroll_to_session_; }
    void select(const std::vector<caliper_live::SessionEntry>& rows, int sel);

    const std::string& input() const { return stream_link_; }
    bool input_active() const { return stream_link_active_; }
    void edit(std::string text, bool active);
    void request_link();
    void request_row(const caliper_live::SessionEntry& row, bool current, bool accepts_links,
                     LandingNavigation& navigation);
    std::string take_session();
    std::string take_link();

    void set_attaching(const std::string& link, std::function<void()> cancel = {});
    const std::string& status() const { return attaching_; }
    bool cancel_row() const { return cancel_attach_ && attach_from_row_; }
    bool cancel_link() const { return cancel_attach_ && !attach_from_row_; }
    void cancel();

private:
    // Sessions: the selection is the session token, so a relist keeps it.
    std::string session_selected_;
    std::string pending_attach_;     // Enter / double-click: attach after the frame
    std::string stream_link_;        // the stream link typed or pasted under the list
    bool stream_link_active_ = false;   // the link field had the keys last frame
    bool attach_from_row_ = false;
    std::string attaching_;
    std::function<void()> cancel_attach_;
    std::string pending_attach_url_; // Attach link: attach after the frame
    bool scroll_to_session_ = false;
};
