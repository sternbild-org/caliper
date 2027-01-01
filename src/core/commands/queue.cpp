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
    shutdown(End(EndReason::shutdown, "The owner of the command queue released it."));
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

void CommandQueue::bind_to_current_thread(std::function<bool(CommandOrigin)> frame_ready) {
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

bool CommandQueue::has_independent_drain() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return headless_.joinable() && owner_ != std::this_thread::get_id();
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
    // The barrier and the close below read the name before the registry sees the invocation.
    if (item.kind == Kind::invoke) item.invocation.name = std::string(current_command_name(item.invocation.name));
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
    // Reserve a place for the owner's close. A full queue must still let
    // the frame request shutdown behind a capture that needs another draw.
    const auto owner_close = [](const Item& i) {
        return i.kind == Kind::invoke && i.invocation.name == "session.close" && i.invocation.local_window();
    };
    if (!next && items_.size() >= options_.max_waiting &&
        (!owner_close(item) || std::any_of(items_.begin(), items_.end(), owner_close)))
        return refuse(CommandResult::failure(
            id, Error(caliper_codes::kCommandQueueFull, "Too many commands already wait to run; try again later.", "")));
    std::future<CommandResult> f = item.promise.get_future();
    items_.insert(next ? items_.begin() : items_.end(), std::move(item));
    if (position && local) {
        owner_ = std::this_thread::get_id();
        *position = next ? 1 : items_.size();  // Stop at this call even if another client submits during the drain.
    }
    work_changed_.notify_one();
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
    item.synchronous = true;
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

std::future<CommandResult> CommandQueue::submit_edits(std::vector<CommandInvocation> edits) {
    const auto valid = [&](const CommandInvocation& edit) {
        const auto* descriptor = find_command_descriptor(edit.name);
        return descriptor && descriptor->mutates && !descriptor->barrier && descriptor->job == JobUse::never &&
               !edit.group.empty() && edit.group == edits.front().group && edit.origin == edits.front().origin &&
               (edit.origin == CommandOrigin::builder || edit.origin == CommandOrigin::ui) &&
               edit.client.empty() && edit.connection.empty() && edit.preview.empty();
    };
    if (edits.empty() || !std::all_of(edits.begin(), edits.end(), valid))
        return ready(CommandResult::failure({}, Error(caliper_codes::kCommandInvalidInvocation,
                                                     "A gesture needs one group of immediate edits.")));
    Item item;
    item.invocation = std::move(edits.front());
    edits.erase(edits.begin());
    item.edits = std::move(edits);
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
    work_changed_.notify_one();
}

void CommandQueue::wait_for_work() {
    std::unique_lock<std::mutex> lock(mutex_);
    // A close in progress is not work. Its next step is a reply or the end.
    work_changed_.wait(lock, [&] { return shut_ || !items_.empty(); });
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
        bool closed = false;  // This drain completed the close.
        ~EndDrain() {
            std::lock_guard<std::mutex> lock(queue.mutex_);
            queue.draining_ = false;
            // The queue is shut down only when nothing of the close remains.
            // A thread that sees the flag can release the session, and the
            // readers already have the end that the owner stated.
            if (closed) {
                queue.shut_ = true;
                queue.owner_ = {};
                queue.work_changed_.notify_all();
                queue.close_changed_.notify_all();
            }
        }
    } end{*this};
    caliper_workspace::WorkspaceLock::NoWait no_wait;
    std::size_t ran = 0;
    while (ran < max) {
        Item item;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            // After the start of a close only replies and close requests wait here.
            if (items_.empty()) break;
            // A suspended read still occupies its queue slot. New commands can pass it.
            if (items_.front().ready) {
                const auto next = std::find_if(items_.begin(), items_.end(),
                    [](const Item& i) { return !i.ready || i.ready->load(); });
                if (next == items_.end()) break;
                std::rotate(items_.begin(), next, std::next(next));
            }
            if (items_.front().barrier && frame_ready_) {
                // A renderer callback can submit work. Only this drain can remove the front.
                const auto origin = items_.front().invocation.origin;
                lock.unlock();
                if (!frame_ready_(origin)) break;
                lock.lock();
            }
            item = std::move(items_.front());
            items_.pop_front();
        }
        ++ran;
        switch (item.kind) {
        case Kind::reply: item.reply(); break;
        case Kind::window: {
            const auto error = item.window();
            // A card with a rule can approve its request only after the rule succeeds.
            if (error) item.promise.set_value(CommandResult::failure({}, error));
            else if (!item.approval.empty()) item.promise.set_value(registry_.dispatch_approval(item.approval, true));
            else item.promise.set_value(CommandResult::success({}, nlohmann::json::object()));
            break;
        }
        case Kind::approve:
        case Kind::invoke: {
            // A replacement card still needs consent. Only an accepted job
            // can replace a local subscriber's receipt with its end.
            const auto control = item.invocation.stream_control;
            const auto* descriptor = item.kind == Kind::invoke ? find_command_descriptor(item.invocation.name) : nullptr;
            const bool read = descriptor && descriptor->effect == CommandEffect::read;
            CommandResult result;
            if (item.resume) {
                item.ready->store(false);
                if (auto answer = item.resume()) {
                    result = std::move(*answer);
                    item.resume = {};
                }
            } else if (item.kind == Kind::approve) {
                result = registry_.dispatch_approval(item.approval, item.reissue);
            } else {
                if (frame_ready_ && read && !item.synchronous) current_read_ = &item;
                result = registry_.dispatch(std::move(item.invocation));
                current_read_ = nullptr;
            }
            if (item.resume) {
                std::lock_guard lock(mutex_);
                (closing_ ? refused_ : items_).push_back(std::move(item));
                continue;
            }
            for (auto& edit : item.edits) {
                if (!result.ok) break;
                const auto origin = edit.origin;
                const auto undo_group = edit.group;
                result = registry_.dispatch(std::move(edit));
                if (result.ok) continue;
                // No other command can enter between a partial gesture and its rollback.
                const auto top = registry_.history_state(1).undo;
                if (!top.empty() && top.front().group == undo_group && top.front().origin == origin) {
                    CommandInvocation undo;
                    undo.name = "history.undo";
                    undo.origin = origin;
                    undo.expected_history_step = top.front().id;
                    auto restored = registry_.dispatch(std::move(undo));
                    if (!restored.ok) result = std::move(restored);
                }
                break;
            }
            if (!read) result.completed = ++completed_;
            end_stream_control(control, result);
            if (item.follow && result.ok && result.result().contains("job"))
                followers_.emplace(result.result().at("job").get<std::uint64_t>(), std::move(item.promise));
            else
                item.promise.set_value(std::move(result));
            break;
        }
        case Kind::deny: item.promise.set_value(registry_.dispatch_denial(item.approval)); break;
        case Kind::close: start_close(std::move(*item.end)); break;
        }
        if (applied_) applied_(token_);
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // A reply that still waits can belong to an open job. The next drain takes it.
        if (!closing_ || !items_.empty()) return ran;
    }
    // Each accepted job owes its end. The close completes in the drain that finds none open.
    if (steps_.open && steps_.open()) return ran;
    finish_close();
    end.closed = true;
    return ran;
}

bool CommandQueue::close(const DrainToken&, End end) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (closing_) return false;
    }
    start_close(std::move(end));
    return true;
}

void CommandQueue::start_close(End end) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (closing_) return;  // The first statement stands.
        closing_ = end;
        // A reply belongs to an accepted job, thus it stays. Each other item
        // ends with command.shutdown after the last job end.
        std::deque<Item> replies;
        for (auto& item : items_) (item.kind == Kind::reply ? replies : refused_).push_back(std::move(item));
        items_.swap(replies);
    }
    if (steps_.cancel) steps_.cancel(token_, end);
}

void CommandQueue::shutdown(End end) {
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (shut_) return;
        const bool owner = owner_ == std::thread::id{} || owner_ == std::this_thread::get_id();
        if (owner && draining_) {
            // A queue item closes its own queue. The drain that runs it and
            // the later drains complete the close.
            lock.unlock();
            start_close(std::move(end));
            return;
        }
        if (!closing_) {
            // The close goes before each item that waits, because the caller
            // asks for the end now. Only the owner runs it.
            Item item;
            item.kind = Kind::close;
            item.end = std::move(end);
            items_.push_front(std::move(item));
            work_changed_.notify_one();
        }
        if (!owner) {
            close_changed_.wait(lock, [&] { return shut_; });
            return;
        }
    }
    for (;;) {
        drain();
        if (is_shut_down()) return;
        wait_for_work();  // The next step is the reply of a worker.
    }
}

void CommandQueue::finish_close() {
    if (steps_.join) steps_.join();
    std::deque<Item> replies, refused;
    std::map<std::uint64_t, std::promise<CommandResult>> followers;
    End end = [&] {
        std::lock_guard<std::mutex> lock(mutex_);
        replies.swap(items_);
        refused.swap(refused_);
        return *closing_;
    }();
    // A reply with no job can arrive after the last check.
    for (auto& item : replies)
        if (item.reply) item.reply();
    for (auto& item : refused) {
        if (item.kind == Kind::close) continue;
        auto result = shutdown_result(item.kind == Kind::invoke ? item.invocation.id : std::string());
        end_stream_control(item.invocation.stream_control, result);
        item.promise.set_value(std::move(result));
    }
    followers.swap(followers_);
    for (auto& follower : followers) follower.second.set_value(shutdown_result({}));
    if (applied_) applied_(token_);
    registry_.stop_commands();
    // The statement follows the last job end and precedes the shutdown flag,
    // thus no thread can see a closed queue while the end is not stated.
    if (steps_.ended) steps_.ended(token_, end);
}

std::optional<QueuedItem> CommandQueue::peek() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (shut_ || items_.empty()) return std::nullopt;
    const Item& front = items_.front();
    QueuedItem out;
    out.kind = front.kind;
    if (front.kind == Kind::invoke) out.invocation = front.invocation;
    out.approval = front.approval;
    return out;
}

bool CommandQueue::is_closing() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return closing_.has_value() && !shut_;
}

std::optional<End> CommandQueue::end() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return closing_;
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
