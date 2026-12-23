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
    std::string command_id;
    GatherInputs gather;
    Reply reply;           // Only a single-leg command uses a typed reply.
    JobPlan plan;          // Only a history move can schedule another leg.
    JobLeg leg;            // The leg that waits for a worker, or that a worker runs.
    // The store writer, from the grant of the claim to the reply. The drain
    // moves it, and only the one leg in flight uses it.
    std::shared_ptr<WriterSlot> writer;
    // A test executor can retain a task after the session withdraws its leg.
    std::shared_ptr<std::function<void()>> manual;
    bool posted = false;   // A worker task holds the leg. The drain sets and clears it.
    bool started = false;  // Only the thread that runs a leg uses it, for one Started event.
    // Who asked for the end before the work was complete: a client or the
    // close of the queue. The first request stands. Only the drain uses it.
    std::optional<End> asked;
    CommandOutput::Finish complete;
    std::function<void(Error)> read_done;
};

CommandJobs::CommandJobs(Session::Impl& session, CommandQueue& queue, EventRing& ring, std::function<bool()> critical_pressure, Worker worker,
                         std::optional<StoreWriter> writer)
    : session_(session), queue_(queue), ring_(ring), critical_pressure_(std::move(critical_pressure)), worker_(std::move(worker)),
      writer_(std::move(writer)) {
    queue_.on_close({[this](const DrainToken& token, const End& end) { cancel_all(token, end); },
                     [this] { return active(); }, [this] { join(); }, {}});
}

CommandJobs::~CommandJobs() {
    queue_.shutdown(End(EndReason::shutdown, "The session released its jobs."));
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
    // The state says what happened to the work. The end says who ended it.
    if (state == JobState::Done) fields.end = end_reason_name(EndReason::normal);
    if (state == JobState::Failed) fields.end = end_reason_name(EndReason::error);
    if (state == JobState::Cancelled)
        fields.end = end_reason_name(job.asked ? job.asked->reason : EndReason::cancelled);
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

CommandOutput CommandJobs::admit(const DrainToken&, const CommandContext& ctx, const ResourceClaims& claims,
                                 JobPlan plan, GatherInputs gather) {
    queue_.check_sequence();
    const auto& inv = ctx.invocation;
    std::string label = inv.name;
    if (inv.args.contains("id") && inv.args["id"].is_string()) label += " " + inv.args["id"].get<std::string>();
    CommandOutput out;
    out.start = [this, claims, id = inv.id, name = inv.name, origin = inv.origin,
                 owner = std::make_shared<const CommandOwner>(inv), label = std::move(label),
                 plan = std::move(plan), gather = std::move(gather)](CommandOutput::Finish complete) mutable {
        const auto number = next_job_id();
        auto& job = *jobs_.emplace(number, std::make_unique<Job>()).first->second;
        job.event = {number, label, JobState::Accepted, 0, {}, {}};
        job.claims = claims;
        job.name = name;
        job.origin = command_origin_name(origin);
        job.command_id = id;
        job.owner = std::move(owner);
        job.gather = std::move(gather);
        job.plan = std::move(plan);
        job.complete = std::move(complete);
        publish(job, JobState::Accepted);
        auto refuse = [this, &job, &label](const std::string& message) {
            job.plan = {};
            job.gather = {};
            // A queued reply owns the end. Cancellation can still request a stop.
            job.posted = true;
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
    queue_.check_sequence();
    Reply end;
    try {
        if (job.gather) {
            // A previous holder can change the session until its reply.
            auto gather = std::exchange(job.gather, {});
            Work work = gather(queue_.token(), session_);
            job.writer = std::move(work.writer);
            job.leg = [run = std::move(work.run), &reply = job.reply](JobControl& control, StoreWriter*) {
                reply = run(control);
            };
        } else if (job.plan) {
            auto step = job.plan(job.control, fault);
            job.leg = std::move(step.leg);
            end = std::move(step.end);
        } else {
            job.leg = {};
            end = fault ? Reply(CommandOutput::fail(fault)) : std::move(job.reply);
        }
        // A history job holds the handle across all its legs. A loader
        // job has the slot in its own input tuple, even on a failed leg.
        const bool writes = job.claims.mode(Resource::store_writer) == ClaimMode::exclusive;
        if (job.leg && writes && job.plan && !job.writer) job.writer = std::make_shared<WriterSlot>();
        if (job.leg && writes != bool(job.writer))
            throw std::logic_error("The worker inputs and the store writer claim disagree.");
        if (job.leg && writes && !*job.writer) {
            if (!writer_) throw std::logic_error("The store writer is unavailable at the grant.");
            *job.writer = std::exchange(writer_, std::nullopt);
        }
    } catch (const std::exception& e) {
        job.leg = {};
        end = CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed, e.what(), job.name));
    } catch (...) {
        job.leg = {};
        end = CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed, "The command plan failed.", job.name));
    }
    if (!job.leg) {
        // Return the receipt before the end so the caller can subscribe.
        if (at_admission) {
            job.posted = true;
            queue_.post_reply([this, &job, end = std::move(end)]() mutable { finish(job, std::move(end)); });
        } else {
            finish(job, std::move(end));
        }
        return;
    }
    // Also during the close of the queue a worker runs each leg. A plan that
    // needs one more leg then has passed its commit point, and its file work
    // can wait for the workspace lock only on a worker.
    post(job);
}

void CommandJobs::read(std::function<void(JobControl&)> task, std::function<void(Error)> done) {
    queue_.check_sequence();
    if (closing_) {
        done(Error(caliper_codes::kCommandShutdown, closing_->message));
        return;
    }
    const auto id = next_job_id();
    auto& job = *jobs_.emplace(id, std::make_unique<Job>()).first->second;
    job.event.job = id;
    job.read_done = std::move(done);
    job.leg = [work = std::move(task)](JobControl& control, StoreWriter*) { work(control); };
    try {
        if (!worker_ && !thread_.joinable()) thread_ = std::thread([this] { work(); });
        post(job);
    } catch (const std::exception& e) {
        withdraw(job);
        finish(job, CommandOutput::fail(Error(caliper_codes::kResolveFailed, e.what())));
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
        job.manual = std::make_shared<std::function<void()>>(std::move(task));
        worker_([pending = std::weak_ptr<std::function<void()>>(job.manual)] {
            if (auto run = pending.lock()) (*run)();
        });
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
        job->manual.reset();
        advance(*job, std::move(fault), false);
    });
}

Error CommandJobs::run_leg(Job& job, const JobLeg& leg) {
    if (job.control.cancelled()) return Error(caliper_codes::kCommandCancelled, "The job was cancelled.", job.name);
    try {
        if (!job.read_done && !std::exchange(job.started, true)) publish(job, JobState::Started);
        leg(job.control, job.writer ? &job.writer->value() : nullptr);
    } catch (const std::exception& e) {
        return Error(caliper_codes::kCommandHandlerFailed, e.what(), job.name);
    } catch (...) {
        return Error(caliper_codes::kCommandHandlerFailed, "The command worker failed.", job.name);
    }
    return {};
}

void CommandJobs::finish(Job& job, Reply out) {
    queue_.check_sequence();
    // A read has no external effect. It can stop until the drain publishes
    // its value. A write closes this window before its first irreversible step.
    if (!job.control.commit())
        out = CommandOutput::fail(Error(caliper_codes::kCommandCancelled,
                                        job.asked ? job.asked->message : "The job was cancelled.", job.name));
    if (job.read_done) {
        auto done = std::move(job.read_done);
        jobs_.erase(job.event.job);
        done(std::move(out.error));
        return;
    }
    // Even a failed file publication can require a refresh of the document.
    if (out.apply) {
        try {
            out.apply(queue_.token(), session_, out);
        } catch (const std::exception& e) {
            out = CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed, e.what(), job.name));
        } catch (...) {
            out = CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed, "The job reply failed.", job.name));
        }
    }
    job.gather = {};
    job.plan = {};
    job.leg = {};
    job.reply = {};
    // Return the writer before another job can receive the claim.
    if (job.writer && *job.writer) writer_ = std::exchange(*job.writer, std::nullopt);
    job.writer.reset();
    const auto id = job.event.job;
    // The claims end with the reply on each path out of this function, also
    // when the completion of the command throws. Each job that waited only
    // for them starts then, in admission order. During the close of the
    // queue, cancel_all() ends the jobs that did not start.
    struct Release {
        CommandJobs& jobs;
        std::uint64_t id;
        ~Release() {
            for (auto next : jobs.claims_.release(id))
                if (!jobs.closing_) jobs.advance(*jobs.jobs_.at(next), {}, false);
        }
    } release{*this, id};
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
    queue_.check_sequence();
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
    job.manual.reset();
    return true;
}

bool CommandJobs::allows(std::uint64_t id, const CommandInvocation& caller) const {
    queue_.check_sequence();
    const auto it = jobs_.find(id);
    return it == jobs_.end() || (it->second->owner && it->second->owner->allows(caller));
}

bool CommandJobs::cancel(const DrainToken&, std::uint64_t id) {
    queue_.check_sequence();
    auto it = jobs_.find(id);
    if (it == jobs_.end() || !it->second->complete) return false; // A finished job has no work to cancel.
    Job& job = *it->second;
    // An interrupt can call a library, thus no lock of this class is held here.
    const bool taken = !withdraw(job);
    const bool requested = job.control.cancel();
    if (requested && !job.asked) job.asked = End(EndReason::cancelled, "The job was cancelled.");
    if (taken) return requested;
    if (!requested) {
        // The plan passed its commit point on the drain, so its next leg runs.
        post(job);
        return false;
    }
    finish(job, {});
    return true;
}

void CommandJobs::cancel_all(const DrainToken&, const End& end) {
    queue_.check_sequence();
    closing_ = end;
    // Withdraw all legs that wait for the worker in one step, before the
    // first request. That request can end the leg that runs, and the worker
    // then looks for the next one. It must find no job that the close ends.
    std::map<std::uint64_t, Job*> waiting;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        waiting.swap(ready_);
    }
    for (auto& [id, job] : waiting) {
        job->posted = false;
        job->manual.reset();
    }
    std::vector<std::uint64_t> open;
    for (auto& [id, job] : jobs_)
        if (job->complete || job->read_done) open.push_back(id);
    for (auto id : open) {
        const auto it = jobs_.find(id);
        if (it == jobs_.end() || (!it->second->complete && !it->second->read_done)) continue;
        Job& job = *it->second;
        const bool taken = job.posted;
        // A job past its commit point refuses the request and reports its
        // real outcome, because its change is half made.
        const bool requested = job.control.cancel();
        // The end of the owner ends the job, thus the job has the reason
        // shutdown for each reason of the close. The text is that of the close.
        if (requested && !job.asked) job.asked = End(EndReason::shutdown, end.message);
        // A leg that a worker runs ends with its reply. The drain applies
        // it in a later turn, and the close of the queue waits for it.
        if (taken) continue;
        // A job that no worker took ends here. A job past its commit point
        // gets its next leg on the worker, as before the close.
        if (requested) finish(job, {});
        else post(job);
    }
}

void CommandJobs::join() {
    queue_.check_sequence();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    changed_.notify_one();
    // No job is open, thus the worker is idle and the join does not wait for work.
    if (thread_.joinable()) thread_.join();
}

// Only the drain owner in the process of the session calls it, as the local
// window of the person does. Thus it reads each end, as the person can.
CommandResult CommandJobs::follow(CommandResult receipt) {
    if (!receipt.ok || !receipt.result().contains("job")) return receipt;
    if (!queue_.can_follow_job())
        return CommandResult::failure(receipt.id, Error(caliper_codes::kCommandWrongThread,
            "Subscribe to the job at submission unless you own a headless drain."));
    const auto id = receipt.result().at("job").get<std::uint64_t>();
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
