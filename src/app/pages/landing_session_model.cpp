// Keep the field intact when a request leaves the session list.
#include "app/pages/landing_session_model.h"

#include <algorithm>
#include <cstddef>
#include <utility>

int LandingSessionModel::step(int row, int step, int count) {
    if (step != 0 && count > 0) {
        row = std::clamp(row + step, 0, count - 1);
        scroll_to_session_ = true;
    }
    return row;
}

void LandingSessionModel::select(const std::vector<caliper_live::SessionEntry>& rows, int sel) {
    scroll_to_session_ = false;
    session_selected_ = sel >= 0 ? rows[(size_t)sel].session : std::string();
}

void LandingSessionModel::edit(std::string text, bool active) {
    stream_link_ = std::move(text);
    stream_link_active_ = active;
}

void LandingSessionModel::request_link() {
    if (!stream_link_.empty()) {
        attach_from_row_ = false;
        pending_attach_url_ = stream_link_;
    }
}

void LandingSessionModel::request_row(const caliper_live::SessionEntry& row, bool current, bool accepts_links,
                                      LandingNavigation& navigation) {
    if (current) navigation.request_live();
    else if (!row.stream_url.empty() && accepts_links) {
        attach_from_row_ = true;
        pending_attach_url_ = row.stream_url;
    } else if (row.stream_url.empty()) pending_attach_ = row.session;
}

std::string LandingSessionModel::take_session() {
    if (pending_attach_.empty()) return {};
    const std::string session = std::move(pending_attach_);
    pending_attach_.clear();
    return session;
}

std::string LandingSessionModel::take_link() {
    if (pending_attach_url_.empty()) return {};
    const std::string link = std::move(pending_attach_url_);
    pending_attach_url_.clear();
    return link;
}

void LandingSessionModel::set_attaching(const std::string& link, std::function<void()> cancel) {
    attaching_ = link.empty() ? std::string() : "Attaching to " + link.substr(0, link.find('?'));
    cancel_attach_ = std::move(cancel);
    if (attaching_.empty()) attach_from_row_ = false;
}

void LandingSessionModel::cancel() {
    auto stop = std::move(cancel_attach_);
    set_attaching({});
    stop();
}
