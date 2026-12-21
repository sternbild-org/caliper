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
    changed_.notify_one();
    return f;
}

std::future<CommandResult> CommandQueue::submit(CommandInvocation invocation) {
    Item item;
    item.kind = Kind::invoke;
    item.invocation = std::move(invocation);
    return enqueue(std::move(item));
}

std::future<CommandResult> CommandQueue::submit_following(CommandInvocation invocation) {
    Item item;
    item.follow = true;
    item.invocation = std::move(invocation);
    return enqueue(std::move(item));
}

void CommandQueue::post_reply(std::function<void()> reply) {
    // A command already has an ID. Its one end cannot compete with new
    // submissions for a queue slot, even during shutdown.
    std::lock_guard<std::mutex> lock(mutex_);
    Item item;
    item.kind = Kind::reply;
    item.reply = std::move(reply);
    items_.push_back(std::move(item));
    changed_.notify_one();
}

void CommandQueue::wait_for_work() {
    std::unique_lock<std::mutex> lock(mutex_);
    changed_.wait(lock, [&] { return shut_ || !items_.empty(); });
}

void CommandQueue::job_ended(std::uint64_t job, const CommandResult& result) {
    auto it = followers_.find(job);
    if (it == followers_.end()) return;
    it->second.set_value(result);
    followers_.erase(it);
}

std::future<CommandResult> CommandQueue::approve(std::string approval_id, bool follow) {
    Item item;
    item.follow = follow;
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

std::size_t CommandQueue::drain(std::size_t max) {
    std::lock_guard<std::mutex> drain_lock(consumer_);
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
        case Kind::reply: item.reply(); break;
        case Kind::approve:
        case Kind::invoke: {
            // A replacement card still needs consent. Only an accepted job
            // can replace a local subscriber's receipt with its end.
            auto result = item.kind == Kind::approve ? registry_.approve(item.approval, true)
                                                     : registry_.invoke(std::move(item.invocation));
            if (item.follow && result.ok && result.result.contains("job"))
                followers_.emplace(result.result.at("job").get<std::uint64_t>(), std::move(item.promise));
            else
                item.promise.set_value(std::move(result));
            break;
        }
        case Kind::deny: item.promise.set_value(registry_.deny(item.approval)); break;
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
        changed_.notify_all();
    }
    std::lock_guard<std::mutex> drain_lock(consumer_);
    // Stop the registry under its own lock so an in-flight invocation
    // cannot park a new card after shutdown collects the open ones.
    registry_.stop_commands();
    if (stop_) stop_();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        items.swap(items_);
    }
    for (auto& item : items) {
        if (item.reply) item.reply();
        else item.promise.set_value(shutdown_result(item.kind == Kind::invoke ? item.invocation.id : std::string()));
    }
}

void CommandQueue::reject_next(Error error) {
    std::lock_guard<std::mutex> drain_lock(consumer_);
    Item item;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // A reply already has a job. Only its end can resolve it.
        if (shut_ || items_.empty() || items_.front().kind == Kind::reply) return;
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
    out.kind = front.kind == Kind::reply ? QueuedItem::Kind::reply : front.kind == Kind::invoke ? QueuedItem::Kind::invoke
               : front.kind == Kind::approve ? QueuedItem::Kind::approve
               : QueuedItem::Kind::deny;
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
