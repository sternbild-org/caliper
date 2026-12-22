// The queue owns pending submissions under its mutex. The drain releases
// the mutex before the registry runs a command or publishes a decision.
#include <core/commands/queue.h>
#include <core/workspace/workspace_files.h>
#include <core/commands/command_table.h>

#include "protocol/caliper_codes.gen.h"
#include "protocol/net/control_gate.h"

#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

namespace caliper_builder {

namespace {

CommandResult shutdown_result(const std::string& id) {
    return CommandResult::failure(id, Error(caliper_codes::kCommandShutdown, "The command queue shut down before this completed.", ""));
}

// The hub of a viewer control waits for the end of its command, not for a later look at the result.
void end_stream_control(const std::shared_ptr<caliper_net::ControlGate>& control, const CommandResult& result) {
    if (!control) return;
    control->finish(result.ok ? std::string() : result.error.message.empty() ? result.error.code : result.error.message);
}

std::future<CommandResult> ready(CommandResult result) {
    std::promise<CommandResult> p;
    p.set_value(std::move(result));
    return p.get_future();
}

}  // namespace

CommandQueue::CommandQueue(CommandRegistry& registry) : CommandQueue(registry, Options{}) {}

CommandQueue::CommandQueue(CommandRegistry& registry, Options options) : registry_(registry), options_(options) {
    if (registry_.queue_) throw std::logic_error("A registry can have only one drain.");
    registry_.queue_ = this;
    if (options_.max_waiting == 0) options_.max_waiting = 1;
}

CommandQueue::~CommandQueue() {
    shutdown();
    if (headless_.joinable()) headless_.join();
    registry_.queue_ = nullptr;
}

void CommandQueue::check_sequence() const {
    std::lock_guard<std::mutex> lock(mutex_);
    // Setup precedes publication. The host binds on adoption and detaches after the last reply.
    if (owner_ != std::thread::id{} && owner_ != std::this_thread::get_id())
        throw std::logic_error(caliper_codes::kCommandWrongThread);
}

const DrainToken& CommandQueue::token() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (owner_ != std::this_thread::get_id() || !draining_)
        throw std::logic_error(caliper_codes::kCommandWrongThread);
    return token_;
}

void CommandQueue::check_owner() {
    const auto here = std::this_thread::get_id();
    if (owner_ == std::thread::id{}) owner_ = here;  // A headless caller can bind on its first drain.
    if (owner_ != here) throw std::logic_error(caliper_codes::kCommandWrongThread);
    if (draining_) throw std::logic_error(caliper_codes::kCommandReentrant);
}

void CommandQueue::bind_to_current_thread(std::function<bool()> frame_ready) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        check_owner();
        frame_ready_ = std::move(frame_ready);
    }
    registry_.set_frame_thread(std::this_thread::get_id());
}

bool CommandQueue::can_follow_job() const {
    std::lock_guard<std::mutex> lock(mutex_);
    // A frame must draw to release a barrier. A handler cannot reenter its drain.
    return owner_ == std::this_thread::get_id() && !frame_ready_ && !draining_;
}

void CommandQueue::start_headless(std::function<void()> after_drain) {
    std::lock_guard<std::mutex> lock(mutex_);
    // A second owner could run a command while the first applies a reply.
    if (closing_ || owner_ != std::thread::id{}) throw std::logic_error(caliper_codes::kCommandWrongThread);
    headless_ = std::thread([this, after_drain = std::move(after_drain)] {
        bind_to_current_thread();
        for (;;) {
            wait_for_work();
            drain();
            if (is_shut_down()) break;
            if (after_drain) after_drain();
        }
    });
    owner_ = headless_.get_id();
}

std::future<CommandResult> CommandQueue::enqueue(Item item, std::size_t* position) {
    const auto refuse = [control = item.invocation.stream_control](CommandResult result) {
        end_stream_control(control, result);
        return ready(std::move(result));
    };
    const auto* descriptor = item.kind == Kind::invoke ? find_command_descriptor(item.invocation.name) : nullptr;
    item.barrier = descriptor && descriptor->barrier;
    // The server submits on the frame thread too, thus the sender names the window and not the thread.
    const auto& sender = item.invocation;
    item.window_edit = (!descriptor || descriptor->mutates) && sender.client.empty() && sender.connection.empty() &&
                       (sender.origin == CommandOrigin::ui || sender.origin == CommandOrigin::builder);
    bool next = false;
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string id = item.kind == Kind::invoke ? item.invocation.id : std::string();
    if (closing_) return refuse(shutdown_result(id));
    const bool local = !headless_.joinable() || owner_ == std::this_thread::get_id();
    if (position && local) {
        if (owner_ != std::thread::id{} && owner_ != std::this_thread::get_id())
            return refuse(CommandResult::failure(id, Error(caliper_codes::kCommandWrongThread,
                "Submit the command to the session thread.")));
        if (draining_)
            return refuse(CommandResult::failure(id, Error(caliper_codes::kCommandReentrant,
                "A handler cannot drain its own queue.")));
        // Only a headless owner may pump earlier work. Two clients have no common order,
        // thus a frame takes the next turn and leaves the work of the others to its drain.
        next = static_cast<bool>(frame_ready_);
        if (next && item.barrier)
            return refuse(CommandResult::failure(id, Error(caliper_codes::kCaptureUnavailable,
                "Submit the capture asynchronously because the frame must draw.")));
        // The edits of one person have an order. A new panel cannot overtake an undo.
        if (next && item.window_edit &&
            std::any_of(items_.begin(), items_.end(), [](const Item& waiting) { return waiting.window_edit; }))
            return refuse(CommandResult::failure(id, Error(caliper_codes::kCommandBusy,
                "An earlier edit of the window waits for the next frame. Try again after it.")));
    }
    // An approval from the active handler completes the current turn. It must
    // consume the card before the next request can decide or withdraw it.
    if (draining_ && owner_ == std::this_thread::get_id() && (item.kind == Kind::approve || item.kind == Kind::deny))
        next = true;
    if (!next && items_.size() >= options_.max_waiting)
        return refuse(CommandResult::failure(
            id, Error(caliper_codes::kCommandQueueFull, "Too many commands already wait to run; try again later.", "")));
    std::future<CommandResult> f = item.promise.get_future();
    items_.insert(next ? items_.begin() : items_.end(), std::move(item));
    if (position && local) {
        owner_ = std::this_thread::get_id();
        *position = next ? 1 : items_.size();  // Stop at this call even if another client submits during the drain.
    }
    changed_.notify_one();
    return f;
}

CommandResult CommandQueue::invoke(CommandInvocation invocation) {
    Item item;
    item.invocation = std::move(invocation);
    return synchronous(std::move(item));
}

CommandResult CommandQueue::decide(const std::string& id, bool allow, bool reissue) {
    Item item;
    item.kind = allow ? Kind::approve : Kind::deny;
    item.approval = id;
    item.reissue = reissue;
    return synchronous(std::move(item));
}

CommandResult CommandQueue::synchronous(Item item) {
    std::size_t position = 0;
    auto result = enqueue(std::move(item), &position);
    if (position) drain(position);
    return result.get();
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
    changed_.wait(lock, [&] { return closing_ || !items_.empty(); });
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
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (shut_) return 0;
        check_owner();
        draining_ = true;
    }
    struct EndDrain {
        CommandQueue& queue;
        ~EndDrain() {
            std::lock_guard<std::mutex> lock(queue.mutex_);
            queue.draining_ = false;
            queue.changed_.notify_all();  // Shutdown can now release the job records.
        }
    } end{*this};
    caliper_workspace::WorkspaceLock::NoWait no_wait;
    std::size_t ran = 0;
    while (ran < max) {
        Item item;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (closing_ || items_.empty()) break;
            if (items_.front().barrier && frame_ready_) {
                // A renderer callback can submit work. Only this drain can remove the front.
                lock.unlock();
                if (!frame_ready_()) break;
                lock.lock();
                if (closing_) break;
            }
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
            const auto control = item.invocation.stream_control;
            auto result = item.kind == Kind::approve ? registry_.dispatch_approval(item.approval, item.reissue)
                                                     : registry_.dispatch(std::move(item.invocation));
            end_stream_control(control, result);
            if (item.follow && result.ok && result.result.contains("job"))
                followers_.emplace(result.result.at("job").get<std::uint64_t>(), std::move(item.promise));
            else
                item.promise.set_value(std::move(result));
            break;
        }
        case Kind::deny: item.promise.set_value(registry_.dispatch_denial(item.approval)); break;
        }
        if (applied_) applied_(token_);
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!closing_) return ran;
    }
    finish_shutdown();
    return ran;
}

void CommandQueue::shutdown() {
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (shut_) return;
        closing_ = true;
        changed_.notify_all();
        if (owner_ != std::thread::id{} && owner_ != std::this_thread::get_id()) {
            // A foreign caller requests the close. The owner still owes every job its end.
            changed_.wait(lock, [&] { return shut_ && !draining_; });
            return;
        }
        if (draining_) return; // This drain finishes the close when its handler returns.
    }
    drain();
}

void CommandQueue::finish_shutdown() {
    std::deque<Item> items;
    // Admission is closed. Keep the history observer until the last job commits.
    if (stop_) stop_();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        items.swap(items_);
    }
    for (auto& item : items) {
        if (item.reply) item.reply();
        else {
            auto result = shutdown_result(item.kind == Kind::invoke ? item.invocation.id : std::string());
            end_stream_control(item.invocation.stream_control, result);
            item.promise.set_value(std::move(result));
        }
    }
    if (applied_) applied_(token_);
    registry_.stop_commands();
    std::lock_guard<std::mutex> lock(mutex_);
    owner_ = {};
    shut_ = true;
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
