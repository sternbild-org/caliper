// The session drain accepts work, commits replies and owns the tray records.
// The worker only takes prepared work and posts a reply, including on error.
#include "core/session/command_jobs.h"
#include "core/events_json.gen.h"
#include "protocol/caliper_codes.gen.h"
#include <algorithm>
#include <utility>

namespace caliper_builder {

struct CommandJobs::Job {
    JobEvent event;
    CommandJob resource;
    std::string name;
    std::string origin;
    Event record;
    std::string command_id;
    JobControl control;
    GatherInputs gather;
    Work work;
    CommandOutput::Finish complete;
};

CommandJobs::CommandJobs(Session::Impl& session, CommandQueue& queue, EventRing& ring,
                         std::function<bool()> critical_pressure, Worker worker)
    : session_(session), queue_(queue), ring_(ring), critical_pressure_(std::move(critical_pressure)),
      manual_(std::move(worker)) {
    queue_.on_shutdown([this] { stop(); });
}

CommandJobs::~CommandJobs() {
    queue_.shutdown();
    clear_finished();
}

void CommandJobs::publish(Job& job, JobState state, std::shared_ptr<const CommandResult> result) {
    Event e;
    e.kind = EventKind::job;
    e.origin = job.origin;
    auto fields = job.event;
    fields.state = state;
    if (result && !result->ok) fields.reason = result->error.message;
    if (state == JobState::Done) fields.progress = 1;  // The complete reply is now visible.
    e.fields = fields;
    e.fields["command"] = job.name;
    if (result && !result->ok) {
        e.fields["code"] = result->error.code;
        e.fields["where"] = result->error.where;
    }
    e.end = std::move(result);
    ring_.publish(std::move(e), &job.record, state == JobState::Removed);
}

CommandOutput CommandJobs::admit(const DrainToken&, const CommandContext& ctx, GatherInputs gather) {
    queue_.check_sequence();
    const auto& inv = ctx.invocation;
    std::string label = inv.name;
    if (inv.args.contains("id") && inv.args["id"].is_string()) label += " " + inv.args["id"].get<std::string>();
    CommandOutput out;
    out.start = [this, resource = ctx.descriptor.job, id = inv.id, name = inv.name, origin = inv.origin, label = std::move(label),
                 gather = std::move(gather)](CommandOutput::Finish complete) mutable {
        const auto number = next_job_id();
        auto& job = *jobs_.emplace(number, std::make_unique<Job>()).first->second;
        job.event = {number, label, JobState::Accepted, 0, {}, {}};
        job.resource = resource;
        job.name = name;
        job.origin = command_origin_name(origin);
        job.command_id = id;
        job.gather = std::move(gather);
        job.complete = std::move(complete);
        publish(job, JobState::Accepted);
        if (critical_pressure_ && critical_pressure_()) {
            job.gather = {};
            // Defer even a refusal until the caller can subscribe to the end.
            queue_.post_reply([this, &job] {
                finish(queue_.token(), job, CommandOutput::fail(Error(caliper_codes::kCommandFailed,
                    "The job was refused due to critical system memory pressure.", job.name)));
            });
        } else {
            waiting_.push_back(&job);
            grant(queue_.token());
        }
        return CommandResult::success(id, {{"job", number}});
    };
    return out;
}

void CommandJobs::grant(const DrainToken& token) {
    if (active_ || waiting_.empty() || stopping_) return;
    active_ = waiting_.front();
    waiting_.pop_front();
    Job& job = *active_;
    auto gather = std::move(job.gather);
    try {
        job.work = gather(token, session_);
        if (manual_) {
            // A manual executor can hold a task beyond cancellation or shutdown.
            manual_leg_ = std::make_shared<std::function<void()>>([this, &job] {
                manual_leg_.reset();
                execute(job);
            });
            manual_([task = std::weak_ptr<std::function<void()>>(manual_leg_)] {
                if (auto run = task.lock()) (*run)();
            });
            return;
        }
        if (!worker_.joinable()) worker_ = std::thread([this] { run(); });
        {
            std::lock_guard<std::mutex> lock(mutex_);
            ready_ = &job;
        }
        changed_.notify_one();
        return;
    } catch (const std::exception& e) {
        queue_.post_reply([this, &job, message = std::string(e.what())] {
            finish(queue_.token(), job, CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed, message, job.name)));
        });
    } catch (...) {
        queue_.post_reply([this, &job] {
            finish(queue_.token(), job, CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed,
                "The job inputs could not be prepared.", job.name)));
        });
    }
}

void CommandJobs::run() {
    for (;;) {
        Job* job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            changed_.wait(lock, [&] { return stopping_ || ready_; });
            if (!ready_) return;
            job = std::exchange(ready_, nullptr);
        }
        execute(*job);
    }
}

void CommandJobs::execute(Job& job) {
    Reply out;
    try {
        auto work = std::move(job.work);
        if (!job.control.cancelled()) {
            publish(job, JobState::Started);
            out = work(job.control);
        }
    } catch (const std::exception& e) {
        out = CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed, e.what(), job.name));
    } catch (...) {
        out = CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed, "The command worker failed.", job.name));
    }
    queue_.post_reply([this, &job, out = std::move(out)]() mutable { finish(queue_.token(), job, std::move(out)); });
}

void CommandJobs::finish(const DrainToken& token, Job& job, Reply out) {
    queue_.check_sequence();
    // A read has no external effect. It can stop until the drain publishes
    // its value. A write closes this window before its first irreversible step.
    if (!job.control.commit())
        out = CommandOutput::fail(Error(caliper_codes::kCommandCancelled, "The job was cancelled.", job.name));
    // Even a failed file publication can require a refresh of the document.
    if (out.apply) {
        try {
            out.apply(token, session_, out);
        } catch (const std::exception& e) {
            out = CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed, e.what(), job.name));
        } catch (...) {
            out = CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed, "The job reply failed.", job.name));
        }
    }
    // Every subscriber needs an end even if the registry cannot record the result.
    auto complete = std::move(job.complete);
    CommandResult result;
    try {
        result = complete(std::move(out));
    } catch (const std::exception& e) {
        result = CommandResult::failure(job.command_id, Error(caliper_codes::kCommandHandlerFailed, e.what(), job.name));
    } catch (...) {
        result = CommandResult::failure(job.command_id, Error(caliper_codes::kCommandHandlerFailed, "The job completion failed.", job.name));
    }
    const auto state = result.ok ? JobState::Done :
        result.error.code == caliper_codes::kCommandCancelled ? JobState::Cancelled : JobState::Failed;
    auto end = std::make_shared<const CommandResult>(std::move(result));
    publish(job, state, end);
    queue_.job_ended(job.event.job, *end);
    finished_.push_back(job.event.job);
    // A snapshot covers one full history of finished jobs. Active jobs
    // keep their entries even when another job fills the history.
    if (finished_.size() > ring_.capacity()) {
        remove(*jobs_.at(finished_.front()));
        finished_.pop_front();
    }
    if (&job == active_) {
        active_ = nullptr;
        grant(token);
    }
}

void CommandJobs::remove(Job& job) {
    publish(job, JobState::Removed);
    jobs_.erase(job.event.job);
}

void CommandJobs::clear_finished() {
    queue_.check_sequence();
    for (auto id : finished_) remove(*jobs_.at(id));
    finished_.clear();
}

Error CommandJobs::conflict(const DrainToken&, CommandJob resource) const {
    queue_.check_sequence();
    // The first unfinished owner has the earliest turn on the single worker.
    for (const auto& [id, job] : jobs_)
        if (job->resource == resource && job->complete) {
            Error busy(caliper_codes::kCommandBusy, "Job " + std::to_string(id) + " reserves this resource until its end.");
            busy.job = id;
            return busy;
        }
    return {};
}

bool CommandJobs::cancel(const DrainToken& token, std::uint64_t id) {
    queue_.check_sequence();
    auto it = jobs_.find(id);
    if (it == jobs_.end() || !it->second->complete) return false; // A finished job has no work to cancel.
    Job& job = *it->second;
    // Only the drain can withdraw a waiting request. A granted job owns its reply.
    const auto pending = std::find(waiting_.begin(), waiting_.end(), &job);
    if (pending != waiting_.end()) waiting_.erase(pending);
    else if (active_ == &job && manual_leg_) {
        manual_leg_.reset();
        job.work = {};
    } else return job.control.cancel();
    job.control.cancel();
    job.gather = {};
    finish(token, job, {});
    return true;
}

void CommandJobs::stop() {
    while (!waiting_.empty()) cancel(queue_.token(), waiting_.front()->event.job);
    if (manual_leg_) cancel(queue_.token(), active_->event.job);
    for (auto& [id, job] : jobs_) job->control.cancel();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    changed_.notify_one();
    if (worker_.joinable()) worker_.join();
}

CommandResult CommandJobs::follow(CommandResult receipt) {
    if (!receipt.ok || !receipt.result.contains("job")) return receipt;
    if (!queue_.can_follow_job())
        return CommandResult::failure(receipt.id, Error(caliper_codes::kCommandWrongThread,
            "Subscribe to the job at submission unless you own a headless drain."));
    const auto id = receipt.result.at("job").get<std::uint64_t>();
    for (;;) {
        auto it = jobs_.find(id);
        if (it == jobs_.end())
            return CommandResult::failure(receipt.id, Error(caliper_codes::kCommandFailed, "The job left the tray."));
        // Only the drain releases the continuation and publishes the end.
        if (!it->second->complete) {
            if (it->second->record.end) return *it->second->record.end;
            return CommandResult::failure(receipt.id, Error(caliper_codes::kCommandShutdown, "The event stream closed."));
        }
        queue_.wait_for_work();
        queue_.drain();
    }
}

}  // namespace caliper_builder
