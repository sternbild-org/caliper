// A scan can publish rows only for the current file revision.
#include "app/builder/builder_piece_list.h"

#include "app/builder/builder_plan.h"

#include <chrono>
#include <utility>

namespace caliper_host {

std::optional<caliper_builder::Error> BuilderPieceList::update(BuilderPort& port, std::uint64_t files) {
    if (files != files_) {
        files_ = files;
        invalidate();
    }
    if (request_ && dirty_) {
        if (request_->wait_for(std::chrono::seconds(0)) != std::future_status::ready) return std::nullopt;
        // A newer workspace revision needs another scan before the pane can show the rows.
        request_.reset();
    }
    if (!request_ && dirty_) {
        dirty_ = false;
        request_ = port.submit(builder_plan::invocation("piece.list", nlohmann::json::object()));
    }
    if (!request_ || request_->wait_for(std::chrono::seconds(0)) != std::future_status::ready) return std::nullopt;
    auto reply = request_->get();
    request_.reset();
    if (!reply.ok) return std::move(reply.error);
    if (pieces_ != reply.result()) {
        pieces_ = reply.result();
        ++revision_;
    }
    return std::nullopt;
}

}  // namespace caliper_host
