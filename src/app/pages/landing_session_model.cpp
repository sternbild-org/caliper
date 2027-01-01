// Keep the field intact when a request leaves the session list.
#include "app/pages/landing_session_model.h"

#include "app/shell/stream_attach.h"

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

bool LandingSessionModel::select(const std::vector<caliper_live::SessionEntry>& rows, int sel, int drawn) {
    scroll_to_session_ = false;
    const bool shown = selection_drawn_ && sel >= 0 && session_selected_ == rows[(size_t)sel].session;
    selection_drawn_ = sel >= 0 && sel == drawn;
    if (sel >= 0) {
        session_selected_ = rows[(size_t)sel].session;
        select_first_ = false;
    } else {
        // As in NSTableView, removal clears the selection. A later row needs a new choice.
        session_selected_.clear();
    }
    return shown;
}

void LandingSessionModel::edit(std::string text, bool active) {
    stream_link_ = std::move(text);
    stream_link_active_ = active;
}

void LandingSessionModel::request_link() {
    if (!stream_link_.empty()) pending_stream_ = {stream_link_};
}

void LandingSessionModel::request_row(const caliper_live::SessionEntry& row, bool current, bool accepts_links,
                                      LandingNavigation& navigation) {
    if (current) navigation.request_live();
    else if (!row.stream_url.empty() && accepts_links) {
        pending_stream_ = {row.stream_url, caliper_host::StreamAttachIntent::Explicit, /*from_row=*/true};
    } else if (row.stream_url.empty()) pending_attach_ = row.session;
}

std::string LandingSessionModel::take_session() {
    if (pending_attach_.empty()) return {};
    const std::string session = std::move(pending_attach_);
    pending_attach_.clear();
    return session;
}

caliper_host::StreamAttachRequest LandingSessionModel::take_stream() {
    return std::exchange(pending_stream_, {});
}

void LandingSessionModel::set_attaching(const caliper_host::StreamAttachRequest& request, std::function<void()> cancel) {
    const auto& link = request.link;
    attaching_ = link.empty() ? std::string() : "Attaching to " + link.substr(0, link.find('?'));
    cancel_attach_ = std::move(cancel);
    // A request can wait in the queue while the previous one still owns Cancel.
    attach_from_row_ = request.from_row;
}

void LandingSessionModel::cancel() {
    auto stop = std::move(cancel_attach_);
    set_attaching({});
    stop();
}
