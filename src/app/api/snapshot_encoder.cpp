// The writer of deferred command results (snapshot_encoder.h).
#include "app/api/snapshot_encoder.h"

#include "protocol/caliper_codes.gen.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

namespace caliper_api {

using caliper_builder::CommandResult;
using caliper_builder::DeferredResult;
using nlohmann::json;

namespace {

// The deferred result of one request, and its text once written. The request owns it.
struct Job {
    std::shared_ptr<const DeferredResult> deferred;
    std::string text;
    bool done = false;
    bool parked = false;   // The client already has this publication. No place in the line while it waits.
    caliper_builder::Error error;
    bool shut_down = false;     // the writer stopped before it was written
};

std::string dump(const json& value) {
    try {
        return value.dump(-1, ' ', false, json::error_handler_t::replace);
    } catch (...) {
        return "null";
    }
}

std::string envelope_text(const CommandResult& r) {
    try {
        return dump(caliper_builder::command_result_to_json(r));
    } catch (...) {
        return command_error_json(r.id, caliper_codes::kCommandHandlerFailed, "The result could not be written as JSON.", "");
    }
}

}  // namespace

struct SnapshotEncoder::State {
    std::mutex m;
    std::condition_variable cv;
    bool stop = false;
    std::thread thread;
    std::deque<std::shared_ptr<Job>> waiting;   // in the order of the writes; a request takes its job out when it ends
    std::uint64_t writes = 0;

    // Under m. The thread starts with the first job; it ends in shutdown(), which the owner of this
    // state calls while it holds it.
    void submit(const std::shared_ptr<Job>& job) {
        if (stop) {
            job->done = job->shut_down = true;
            return;
        }
        if (!thread.joinable()) thread = std::thread([this] { run(); });
        waiting.push_back(job);
        cv.notify_one();
    }

    void run() {
        std::unique_lock<std::mutex> lock(m);
        for (;;) {
            cv.wait(lock, [this] { return stop || !waiting.empty(); });
            if (stop) return;
            const std::shared_ptr<Job> job = std::move(waiting.front());
            waiting.pop_front();
            lock.unlock();
            std::string text;
            caliper_builder::Error error;
            try {
                if (auto value = job->deferred->try_write(error)) text = dump(*value);
            } catch (...) {
                error = caliper_builder::Error(caliper_codes::kCommandHandlerFailed, "The result could not be written as JSON.");
            }
            lock.lock();
            job->text = std::move(text);
            job->error = std::move(error);
            if (job->text.empty() && !job->error) {
                job->parked = true;
            } else {
                job->done = true;
                job->deferred.reset();
                ++writes;
            }
        }
    }

    // Stops the thread and answers every job that still waits.
    void shutdown() {
        std::thread t;
        {
            std::lock_guard<std::mutex> lock(m);
            stop = true;
            t = std::move(thread);
            cv.notify_all();
        }
        if (t.joinable()) t.join();
        std::lock_guard<std::mutex> lock(m);
        for (const auto& job : waiting) {
            job->done = job->shut_down = true;
            job->deferred.reset();
        }
        waiting.clear();
    }
};

namespace {

class EncodedCommand final : public PendingCommand {
public:
    EncodedCommand(std::shared_ptr<SnapshotEncoder::State> state, std::future<CommandResult> result)
        : state_(std::move(state)), result_(std::move(result)) {}

    ~EncodedCommand() override {
        if (!job_) return;
        std::lock_guard<std::mutex> lock(state_->m);
        auto& line = state_->waiting;
        line.erase(std::remove(line.begin(), line.end(), job_), line.end());
    }

    bool ready() override {
        std::lock_guard<std::mutex> own(m_);
        if (!job_ && envelope_.empty() && !answered_) {
            if (!result_.valid() || result_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
            CommandResult r;
            try {
                r = result_.get();
            } catch (...) {
                envelope_ = command_error_json("", caliper_codes::kCommandShutdown,
                                               "The command layer went away before this completed.", "");
                answered_ = true;
                return true;
            }
            id_ = r.id;
            completed_ = r.completed;
            if (!r.ok || !r.deferred) {
                envelope_ = envelope_text(r);
                answered_ = true;
                return true;
            }
            job_ = std::make_shared<Job>();
            job_->deferred = std::move(r.deferred);
            std::lock_guard<std::mutex> lock(state_->m);
            state_->submit(job_);
        }
        if (answered_) return true;
        std::lock_guard<std::mutex> lock(state_->m);
        if (job_->parked && (state_->stop || job_->deferred->ready())) {
            job_->parked = false;
            state_->submit(job_);
        }
        return job_->done;
    }

    std::string envelope() override {
        std::lock_guard<std::mutex> own(m_);
        if (answered_) return std::move(envelope_);
        {
            std::lock_guard<std::mutex> lock(state_->m);
            if (!job_->done) return command_error_json(id_, caliper_codes::kCommandShutdown, "The result is not written yet.", "");
        }
        if (job_->shut_down)
            return command_error_json(id_, caliper_codes::kCommandShutdown, "The app closed before the result was written.", "");
        if (job_->error)
            return command_error_json(id_, job_->error.code, job_->error.message, job_->error.where);
        // The envelope of command_result_to_json(), with the written text as its result.
        return "{\"id\":" + dump(json(id_)) + ",\"ok\":true,\"result\":" + job_->text + "}";
    }

    std::uint64_t completed() const override {
        std::lock_guard<std::mutex> own(m_);
        return completed_;
    }

private:
    mutable std::mutex m_;          // ready() and envelope() may come from two threads
    bool answered_ = false;         // envelope_ holds the answer, with no write
    std::shared_ptr<SnapshotEncoder::State> state_;
    std::future<CommandResult> result_;
    std::string id_;
    std::uint64_t completed_ = 0;
    std::string envelope_;
    std::shared_ptr<Job> job_;
};

}  // namespace

SnapshotEncoder::SnapshotEncoder() : state_(std::make_shared<State>()) {}

SnapshotEncoder::~SnapshotEncoder() { shutdown(); }

std::unique_ptr<PendingCommand> SnapshotEncoder::pending(std::future<CommandResult> result) {
    return std::make_unique<EncodedCommand>(state_, std::move(result));
}

void SnapshotEncoder::shutdown() { state_->shutdown(); }

std::size_t SnapshotEncoder::waiting() const {
    std::lock_guard<std::mutex> lock(state_->m);
    return state_->waiting.size();
}

std::uint64_t SnapshotEncoder::writes() const {
    std::lock_guard<std::mutex> lock(state_->m);
    return state_->writes;
}

bool SnapshotEncoder::running() const {
    std::lock_guard<std::mutex> lock(state_->m);
    return state_->thread.joinable();
}

}  // namespace caliper_api
