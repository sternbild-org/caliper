// The session drain accepts work, commits replies and owns the tray records.
// The worker only takes prepared work and posts a reply, including on error.
#include "core/session/command_jobs.h"
#include "core/events_json.gen.h"
#include "protocol/caliper_codes.gen.h"
#include <algorithm>
#include <utility>
#include <vector>

namespace caliper_builder {

struct CommandJobs::Job {
    JobEvent event;
    ResourceClaims claims;
    std::string name;
    std::string origin;
    // The submitter of the command. Only it and the person read the end and
    // cancel the job.
    std::shared_ptr<const CommandOwner> owner;
    Event record;
    JobControl control;
    JobPlan plan;
    JobLeg leg;            // The leg that waits for a worker, or that a worker runs.
    // The store writer, from the grant of the claim to the reply. The drain
    // moves it, and only the one leg in flight uses it.
    std::optional<StoreWriter> writer;
    bool posted = false;   // A worker task holds the leg. The drain sets and clears it.
    bool started = false;  // Only the thread that runs a leg uses it, for one Started event.
    CommandOutput::Finish complete;
};

CommandJobs::CommandJobs(CommandQueue& queue, EventRing& ring, std::function<bool()> critical_pressure, Worker worker,
                         std::optional<StoreWriter> writer)
    : queue_(queue), ring_(ring), critical_pressure_(std::move(critical_pressure)), worker_(std::move(worker)),
      writer_(std::move(writer)) {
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
    e.owner = job.owner;
    ring_.publish(std::move(e), &job.record, state == JobState::Removed);
}

CommandOutput CommandJobs::prepare(const CommandContext& ctx, Work work) {
    return one_leg(ctx, [work = std::move(work)](JobTools& tools) { return work(tools.control); });
}

CommandOutput CommandJobs::prepare_store(const CommandContext& ctx, StoreWork work) {
    return one_leg(ctx, [work = std::move(work)](JobTools& tools) { return work(tools.store(), tools.control); });
}

CommandOutput CommandJobs::one_leg(const CommandContext& ctx, std::function<CommandOutput(JobTools&)> work) {
    // The leg leaves its output in a shared value, and the next call of the
    // plan on the drain returns it. A fault of the leg replaces the output.
    auto out = std::make_shared<CommandOutput>();
    return prepare(ctx, ctx.descriptor.claims,
        [work = std::move(work), out, ran = false](JobControl&, const Error& fault) mutable -> JobStep {
            if (fault) return {{}, CommandOutput::fail(fault)};
            if (ran) return {{}, std::move(*out)};
            ran = true;
            return {[work = std::move(work), out](JobTools& tools) { *out = work(tools); }, {}};
        });
}

CommandOutput CommandJobs::prepare(const CommandContext& ctx, const ResourceClaims& claims, JobPlan plan) {
    const auto& inv = ctx.invocation;
    std::string label = inv.name;
    if (inv.args.contains("id") && inv.args["id"].is_string()) label += " " + inv.args["id"].get<std::string>();
    CommandOutput out;
    out.start = [this, claims, id = inv.id, name = inv.name, origin = inv.origin,
                 owner = std::make_shared<const CommandOwner>(inv), label = std::move(label),
                 plan = std::move(plan)](CommandOutput::Finish complete) mutable {
        const auto number = next_job_id();
        auto& job = *jobs_.emplace(number, std::make_unique<Job>()).first->second;
        job.event = {number, label, JobState::Accepted, 0, {}, {}};
        job.claims = claims;
        job.name = name;
        job.origin = command_origin_name(origin);
        job.owner = std::move(owner);
        job.plan = std::move(plan);
        job.complete = std::move(complete);
        publish(job, JobState::Accepted);
        auto refuse = [this, &job, &label](const std::string& message) {
            job.plan = {};  // A refused job must release its workspace snapshot.
            // Defer even a refusal until the caller can subscribe to the end.
            queue_.post_reply([this, &job, error = Error(caliper_codes::kCommandFailed, message, label)] {
                finish(job, CommandOutput::fail(error));
            });
        };
        if (critical_pressure_ && critical_pressure_()) {
            refuse("The job was refused due to critical system memory pressure.");
        } else try {
            if (!worker_ && !thread_.joinable()) thread_ = std::thread([this] { work(); });
            if (claims_.admit(number, claims)) advance(job, {}, true);
        } catch (const std::system_error& e) {
            refuse(e.what());
        }
        return CommandResult::success(id, {{"job", number}});
    };
    return out;
}

void CommandJobs::advance(Job& job, Error fault, bool at_admission) {
    // Only a granted job advances. The exclusive claim on the store writer
    // is the grant of the handle, thus no second job can have it.
    if (!job.writer && writer_ && job.claims.mode(Resource::store_writer) == ClaimMode::exclusive)
        job.writer = std::exchange(writer_, std::nullopt);
    for (;;) {
        JobStep step;
        try {
            step = job.plan(job.control, fault);
        } catch (const std::exception& e) {
            step = {{}, CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed, e.what(), job.name))};
        } catch (...) {
            step = {{}, CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed, "The command plan failed.", job.name))};
        }
        if (!step.leg) {
            // At admission the caller has no receipt yet. Defer the end
            // until the caller can subscribe to it.
            if (at_admission)
                queue_.post_reply([this, &job, out = std::move(step.end)]() mutable { finish(job, std::move(out)); });
            else
                finish(job, std::move(step.end));
            return;
        }
        if (!stopped_) {
            job.leg = std::move(step.leg);
            post(job);
            return;
        }
        // After the stop no worker takes a leg. A plan that needs one more
        // leg has passed its commit point, thus the drain completes it here.
        fault = run_leg(job, step.leg);
    }
}

void CommandJobs::post(Job& job) {
    const auto id = job.event.job;
    job.posted = true;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ready_[id] = &job;
    }
    auto task = [this, id] { run(id); };
    if (worker_) {
        worker_(std::move(task));
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tasks_.push_back(std::move(task));
    }
    changed_.notify_one();
}

void CommandJobs::work() {
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            changed_.wait(lock, [&] { return stopping_ || !tasks_.empty(); });
            if (tasks_.empty()) return;
            task = std::move(tasks_.front());
            tasks_.pop_front();
        }
        task();
    }
}

void CommandJobs::run(std::uint64_t id) {
    Job* job;
    {
        // A withdrawn job has no entry. Its end is already on the drain.
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = ready_.find(id);
        if (it == ready_.end()) return;
        job = it->second;
        ready_.erase(it);
    }
    Error fault = run_leg(*job, job->leg);
    queue_.post_reply([this, job, fault = std::move(fault)]() mutable {
        job->posted = false;
        advance(*job, std::move(fault), false);
    });
}

Error CommandJobs::run_leg(Job& job, const JobLeg& leg) {
    if (job.control.cancelled()) return Error(caliper_codes::kCommandCancelled, "The job was cancelled.", job.name);
    try {
        if (!std::exchange(job.started, true)) publish(job, JobState::Started);
        JobTools tools{job.control, job.writer ? &*job.writer : nullptr};
        leg(tools);
    } catch (const std::exception& e) {
        return Error(caliper_codes::kCommandHandlerFailed, e.what(), job.name);
    } catch (...) {
        return Error(caliper_codes::kCommandHandlerFailed, "The command worker failed.", job.name);
    }
    return {};
}

void CommandJobs::finish(Job& job, CommandOutput out) {
    // A read has no external effect. It can stop until the drain publishes
    // its value. A write closes this window before its first irreversible step.
    if (!job.control.commit())
        out = CommandOutput::fail(Error(caliper_codes::kCommandCancelled, "The job was cancelled.", job.name));
    job.plan = {};
    job.leg = {};
    // The handle returns with the reply, before the next holder starts.
    if (job.writer) writer_ = std::exchange(job.writer, std::nullopt);
    const auto id = job.event.job;
    // The claims end with the reply on each path out of this function, also
    // when the completion of the command throws. Each job that waited only
    // for them starts then, in admission order. After the stop, stop() ends
    // the jobs that did not start.
    struct Release {
        CommandJobs& jobs;
        std::uint64_t id;
        ~Release() {
            for (auto next : jobs.claims_.release(id))
                if (!jobs.stopped_) jobs.advance(*jobs.jobs_.at(next), {}, false);
        }
    } release{*this, id};
    auto complete = std::move(job.complete);
    auto result = complete(std::move(out));
    const auto state = result.ok ? JobState::Done :
        result.error.code == caliper_codes::kCommandCancelled ? JobState::Cancelled : JobState::Failed;
    auto end = std::make_shared<const CommandResult>(std::move(result));
    publish(job, state, end);
    queue_.job_ended(id, *end);
    finished_.push_back(id);
    // A snapshot covers one full history of finished jobs. Active jobs
    // keep their entries even when another job fills the history.
    if (finished_.size() > ring_.capacity()) {
        remove(*jobs_.at(finished_.front()));
        finished_.pop_front();
    }
}

void CommandJobs::remove(Job& job) {
    publish(job, JobState::Removed);
    jobs_.erase(job.event.job);
}

void CommandJobs::clear_finished() {
    for (auto id : finished_) remove(*jobs_.at(id));
    finished_.clear();
}

bool CommandJobs::withdraw(Job& job) {
    // A job that waits for its claims has no leg on a worker. For a posted
    // leg, taking it and withdrawing it are mutually exclusive. After a
    // worker takes it, only the reply of that worker can end the job.
    if (!job.posted) return true;
    std::lock_guard<std::mutex> lock(mutex_);
    if (ready_.erase(job.event.job) == 0) return false;
    job.posted = false;
    return true;
}

bool CommandJobs::allows(std::uint64_t id, const CommandInvocation& caller) const {
    const auto it = jobs_.find(id);
    return it == jobs_.end() || it->second->owner->allows(caller);
}

bool CommandJobs::cancel(std::uint64_t id) {
    auto it = jobs_.find(id);
    if (it == jobs_.end() || !it->second->complete) return false; // A finished job has no work to cancel.
    Job& job = *it->second;
    // An interrupt can call a library, thus no lock of this class is held here.
    if (!withdraw(job)) return job.control.cancel();
    if (!job.control.cancel()) {
        // The plan passed its commit point on the drain, so its next leg runs.
        post(job);
        return false;
    }
    finish(job, {});
    return true;
}

void CommandJobs::stop() {
    stopped_ = true;
    std::vector<std::uint64_t> open;
    for (auto& [id, job] : jobs_)
        if (job->complete) open.push_back(id);
    for (auto id : open) {
        const auto it = jobs_.find(id);
        if (it == jobs_.end() || !it->second->complete) continue;
        Job& job = *it->second;
        // A leg that a worker runs ends with its reply, which the shutdown
        // of the queue still applies.
        if (!withdraw(job)) {
            job.control.cancel();
            continue;
        }
        // A job that no worker took ends here. A job past its commit point
        // completes its legs on this thread, because its change is half made.
        if (job.control.cancel()) {
            finish(job, {});
        } else {
            JobLeg leg = std::move(job.leg);
            advance(job, run_leg(job, leg), false);
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    changed_.notify_one();
    if (thread_.joinable()) thread_.join();
}

// Only the drain owner in the process of the session calls it, as the local
// window of the person does. Thus it reads each end, as the person can.
CommandResult CommandJobs::follow(CommandResult receipt) {
    if (!receipt.ok || !receipt.result.contains("job")) return receipt;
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
