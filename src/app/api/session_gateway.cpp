// The command gateway over the builder session (session_gateway.h).
#include "app/api/session_gateway.h"
#include "app/api/snapshot_encoder.h"

#include "protocol/caliper_codes.gen.h"

#include <core/commands/command_table.h>
#include <core/session/events.h>
#include <core/session/runner_commands.h>
#include <core/session/session.h>

#include <nlohmann/json.hpp>

#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>

namespace caliper_api {

namespace {

using caliper_builder::CommandInvocation;
using caliper_builder::CommandOrigin;
using caliper_builder::CommandResult;
using caliper_builder::Error;
using nlohmann::json;

// JSON text of a value; a string that is not UTF-8 is written with U+FFFD in
// its place rather than failing.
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

// An answer known when the command is handed over.
class ReadyCommand final : public PendingCommand {
public:
    explicit ReadyCommand(std::string text) : text_(std::move(text)) {}
    bool ready() override { return true; }
    std::string envelope() override { return std::move(text_); }

private:
    std::string text_;
};

// A command in the session's queue.
class QueuedCommand final : public PendingCommand {
public:
    explicit QueuedCommand(std::future<CommandResult> f, std::function<void()> cancel = {}, bool follow = false)
        : f_(std::move(f)), cancel_(std::move(cancel)), follow_(follow) {}
    bool follows_events() const override { return follow_; }
    ~QueuedCommand() override {
        // A delivered answer consumes the future. Only an abandoned request
        // still needs to interrupt its wait.
        if (cancel_ && f_.valid()) cancel_();
    }
    bool ready() override {
        return f_.valid() && f_.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }
    std::string envelope() override {
        try {
            return envelope_text(f_.get());
        } catch (...) {
            return command_error_json("", caliper_codes::kCommandShutdown, "The command layer went away before this completed.",
                                      "");
        }
    }

private:
    std::future<CommandResult> f_;
    std::function<void()> cancel_;
    const bool follow_;
};

std::string refused(const std::string& id, const char* code, const char* message, const char* where) {
    return envelope_text(CommandResult::failure(id, Error(code, message, where)));
}

class SessionGateway final : public CommandGateway {
public:
    explicit SessionGateway(caliper_builder::Session& session)
        : session_(session), table_(dump(caliper_builder::command_table_to_json())), agent_table_(agent_table()) {}

    std::string table_json() const override { return table_; }
    std::string agent_table_json() const override { return agent_table_; }

    std::unique_ptr<PendingCommand> submit(CommandRequest request) override {
        try {
            RequestInvocation r = request_invocation(std::move(request));
            if (!r.refused.empty()) return ready_command(std::move(r.refused));
            return session_command(session_, std::move(r.invocation), &encoder_);
        } catch (...) {
            return ready_command(refused(request.id, caliper_codes::kCommandHandlerFailed,
                                         "The command could not be handed to the command layer.", ""));
        }
    }

    std::string approval_json(const std::string& approval_id, const std::string& browser_session) override {
        try {
            return approval_state_json(approval_id, session_.registry().approval_decided(approval_id),
                                       session_.registry().pending_approvals(), browser_session);
        } catch (...) {
            return "{\"approval\":null,\"state\":\"unknown\"}";
        }
    }

private:
    caliper_builder::Session& session_;
    const std::string table_;
    const std::string agent_table_;
    // page.snapshot's writer; its thread ends with the gateway.
    SnapshotEncoder encoder_;

    // The table without the commands agents may not run (`agents: false`).
    static std::string agent_table() {
        json table = caliper_builder::command_table_to_json();
        json kept = json::array();
        for (auto& c : table["commands"])
            if (c.value("agents", true)) kept.push_back(std::move(c));
        table["commands"] = std::move(kept);
        return dump(table);
    }
};

}  // namespace

std::unique_ptr<PendingCommand> session_command(caliper_builder::Session& session,
                                                caliper_builder::CommandInvocation invocation,
                                                SnapshotEncoder* encoder) {
    if (encoder && invocation.name == "page.snapshot") {
        std::string slot = snapshot_slot(invocation);
        return encoder->pending(session.queue().submit(std::move(invocation)), std::move(slot));
    }
    if (invocation.name != "events.wait") return queued_command(session.queue().submit(std::move(invocation)));
    // A long poll (design/instruments.md, Long Poll): the server holds the
    // request until its PendingCommand is ready, and a thread of its own waits
    // in wait_for_events(), so that neither the server nor the frame thread
    // blocks. The hold is taken here, while the session is open, so that
    // Session::close() waits until the thread has left wait_for_events(); a
    // closed session's queue and ring answer at once.
    const bool follow = caliper_builder::is_event_follow(invocation.args);
    auto done = std::make_shared<std::promise<CommandResult>>();
    std::future<CommandResult> result = done->get_future();
    auto hold = std::make_unique<caliper_builder::EventWaitHold>(session.events());
    auto cancelled = std::make_shared<std::atomic<bool>>(false);
    std::thread([done, cancelled, hold = std::move(hold), queue = &session.queue(), ring = &session.events(),
                 inv = std::move(invocation)]() mutable {
        const std::string id = inv.id;
        CommandResult r = CommandResult::failure(id, Error(caliper_codes::kCommandHandlerFailed, "events.wait failed.", ""));
        try {
            r = caliper_builder::wait_for_events(*queue, *ring, std::move(inv), cancelled.get());
        } catch (...) {
        }
        hold.reset();   // the session may close from here on
        done->set_value(std::move(r));
    }).detach();
    return std::make_unique<QueuedCommand>(std::move(result), [ring = session.events().weak_from_this(), cancelled] {
        if (auto events = ring.lock()) events->cancel_wait(*cancelled);
    }, follow);
}

std::shared_ptr<CommandGateway> make_session_gateway(caliper_builder::Session& session) {
    return std::make_shared<SessionGateway>(session);
}

RequestInvocation request_invocation(CommandRequest request) {
    RequestInvocation r;
    json args = json::parse(request.args, nullptr, false);
    if (args.is_discarded() || !args.is_object()) {
        r.refused = refused(request.id, caliper_codes::kCommandInvalidArgs, "The arguments are a JSON object.", "args");
        return r;
    }
    // The server takes the origin from the token: ui only from the browser
    // session's token (api_server.h, THE BROWSER SESSION), never builder.
    const auto origin = caliper_builder::command_origin_from_name(request.origin);
    if (!origin || (*origin != CommandOrigin::api && *origin != CommandOrigin::mcp && *origin != CommandOrigin::agent &&
                    *origin != CommandOrigin::viewer && *origin != CommandOrigin::ui)) {
        r.refused = refused(request.id, caliper_codes::kCommandInvalidInvocation,
                            "The origin is api, mcp, agent, viewer or ui.", "origin");
        return r;
    }
    r.invocation.id = std::move(request.id);
    r.invocation.name = std::move(request.name);
    r.invocation.args = std::move(args);
    r.invocation.origin = *origin;
    if (*origin == CommandOrigin::viewer) r.invocation.stream_run_state = std::move(request.stream_run_state);
    // The token's client names an agent the app started, or the browser
    // session (client browser, origin ui); no other token has one.
    if (*origin == CommandOrigin::agent || *origin == CommandOrigin::ui) r.invocation.client = std::move(request.client);
    if (*origin == CommandOrigin::ui) {
        r.invocation.session = std::move(request.session);
        // The context of the person's control, which the server takes from
        // the browser session token only, as the app window sets it.
        r.invocation.source_panel = std::move(request.source_panel);
        r.invocation.parameter_drag = request.parameter_drag;
        r.invocation.control_attachment = std::move(request.control_attachment);
    }
    r.invocation.agent_turn = std::move(request.agent_turn);
    r.invocation.turn_open = std::move(request.turn_open);
    r.invocation.group = std::move(request.group);
    r.invocation.preview = std::move(request.preview);
    return r;
}

std::unique_ptr<PendingCommand> ready_command(std::string envelope) {
    return std::make_unique<ReadyCommand>(std::move(envelope));
}

std::unique_ptr<PendingCommand> queued_command(std::future<CommandResult> result) {
    return std::make_unique<QueuedCommand>(std::move(result));
}

std::string approval_state_json(const std::string& approval_id, bool decided,
                                const std::vector<caliper_builder::PendingApproval>& pending,
                                const std::string& browser_session) {
    try {
        json j{{"approval", approval_id}, {"state", "unknown"}};
        if (decided) {
            j["state"] = "decided";
        } else {
            for (const auto& p : pending) {
                if (p.approval != approval_id) continue;
                // What the person is asked about: the command, who sent it,
                // and its review, such as a blueprint edit's diff and warnings.
                j["state"] = "pending";
                j["name"] = p.invocation.name;
                j["origin"] = caliper_builder::command_origin_name(p.invocation.origin);
                const bool show_review = p.invocation.name != "run.start" ||
                                         caliper_builder::browser_owns_run_approval(p, browser_session);
                j["review"] = show_review ? p.review : json(nullptr);
                if (show_review && p.invocation.name == "run.start") {
                    if (const auto interpreter = caliper_builder::run_review_interpreter(p.review))
                        j["review"]["interpreter"]["path"] = caliper_builder::run_review_path_text(interpreter->path);
                }
                break;
            }
        }
        return dump(j);
    } catch (...) {
        return "{\"approval\":null,\"state\":\"unknown\"}";
    }
}

}  // namespace caliper_api
