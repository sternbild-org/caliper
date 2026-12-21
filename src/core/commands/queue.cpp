// The queue owns pending submissions under its mutex. The drain releases
// the mutex before the registry runs a command or publishes a decision.
#include <core/commands/queue.h>

#include "protocol/caliper_codes.gen.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace caliper_builder {

namespace {

CommandResult shutdown_result(const std::string& id) {
    return CommandResult::failure(id, Error(caliper_codes::kCommandShutdown, "The command queue shut down before this completed.", ""));
}

std::future<CommandResult> ready(CommandResult result) {
    std::promise<CommandResult> p;
    p.set_value(std::move(result));
    return p.get_future();
}

}  // namespace

CommandQueue::CommandQueue(CommandRegistry& registry) : CommandQueue(registry, Options{}) {}

CommandQueue::CommandQueue(CommandRegistry& registry, Options options) : registry_(registry), options_(options) {
    if (options_.max_waiting == 0) options_.max_waiting = 1;
}

CommandQueue::~CommandQueue() { shutdown(); }

std::future<CommandResult> CommandQueue::enqueue(Item item) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string id = item.kind == Kind::invoke ? item.invocation.id : std::string();
    if (shut_) return ready(shutdown_result(id));
    if (items_.size() >= options_.max_waiting)
        return ready(CommandResult::failure(
            id, Error(caliper_codes::kCommandQueueFull, "Too many commands already wait to run; try again later.", "")));
    std::future<CommandResult> f = item.promise.get_future();
    items_.push_back(std::move(item));
    return f;
}

std::future<CommandResult> CommandQueue::submit(CommandInvocation invocation) {
    Item item;
    item.kind = Kind::invoke;
    item.invocation = std::move(invocation);
    return enqueue(std::move(item));
}

std::future<CommandResult> CommandQueue::approve(std::string approval_id) {
    Item item;
    item.kind = Kind::approve;
    item.approval = std::move(approval_id);
    return enqueue(std::move(item));
}

std::future<CommandResult> CommandQueue::deny(std::string approval_id) {
    Item item;
    item.kind = Kind::deny;
    item.approval = std::move(approval_id);
    return enqueue(std::move(item));
}

std::future<CommandResult> CommandQueue::cancel_approval(std::string approval_id) {
    Item item;
    item.kind = Kind::cancel;
    item.approval = std::move(approval_id);
    return enqueue(std::move(item));
}

std::size_t CommandQueue::drain(std::size_t max) {
    std::size_t ran = 0;
    while (ran < max) {
        Item item;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (shut_ || items_.empty()) break;
            item = std::move(items_.front());
            items_.pop_front();
        }
        ++ran;
        switch (item.kind) {
        case Kind::invoke: item.promise.set_value(registry_.invoke(std::move(item.invocation))); break;
        case Kind::approve:
            // A changed review needs new consent. The old outcome names its replacement.
            item.promise.set_value(registry_.approve(item.approval, true));
            break;
        case Kind::deny: item.promise.set_value(registry_.deny(item.approval)); break;
        case Kind::cancel: item.promise.set_value(registry_.cancel_approval(item.approval)); break;
        }
    }
    return ran;
}

void CommandQueue::shutdown() {
    std::deque<Item> items;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (shut_) return;
        shut_ = true;
        items.swap(items_);
    }
    for (auto& item : items)
        item.promise.set_value(shutdown_result(item.kind == Kind::invoke ? item.invocation.id : std::string()));
    // Stop the registry under its own lock so an in-flight invocation
    // cannot park a new card after shutdown collects the open ones.
    registry_.stop_commands();
}

void CommandQueue::reject_next(Error error) {
    Item item;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (shut_ || items_.empty()) return;
        item = std::move(items_.front());
        items_.pop_front();
    }
    auto result = item.kind == Kind::invoke
        ? CommandResult::failure(item.invocation.id, std::move(error))
        : registry_.cancel_approval(item.approval, std::move(error));
    item.promise.set_value(std::move(result));
}

std::optional<QueuedItem> CommandQueue::peek() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (shut_ || items_.empty()) return std::nullopt;
    const Item& front = items_.front();
    QueuedItem out;
    out.kind = front.kind == Kind::invoke ? QueuedItem::Kind::invoke
               : front.kind == Kind::approve ? QueuedItem::Kind::approve
               : front.kind == Kind::deny ? QueuedItem::Kind::deny : QueuedItem::Kind::cancel;
    if (front.kind == Kind::invoke) out.invocation = front.invocation;
    out.approval = front.approval;
    return out;
}

bool CommandQueue::is_shut_down() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return shut_;
}

std::size_t CommandQueue::waiting() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return items_.size();
}

std::optional<CommandResult> CommandQueue::approval_outcome(const std::string& approval_id) const {
    return registry_.approval_outcome(approval_id);
}

}  // namespace caliper_builder
