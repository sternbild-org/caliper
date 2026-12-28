// Caliper CLI reads the compiled command rows and owns one connection per verb.
// Parsing and event reads run on the caller thread. Only the result goes to stdout.
#include "cli/cli.h"
#include "agent/mcp/app_client.h"
#include "core/commands/command_table.h"
#include "core/commands/former_names.gen.h"
#include "core/commands/schema.h"
#include "core/end.h"
#include "core/events_json.gen.h"
#include "protocol/caliper_codes.gen.h"
#include "protocol/net/hub.h"

namespace caliper_host {
namespace cb = caliper_builder;
using nlohmann::json;

bool command_group(const std::string& group) {
    const auto holds = [&](std::string_view name) { return name.substr(0, name.find('.')) == group; };
    // A rename can take the last command out of a group.
    return std::any_of(cb::command_table().begin(), cb::command_table().end(), [&](const auto& d) { return holds(d.name); }) ||
           std::any_of(cb::generated::kFormerNames.begin(), cb::generated::kFormerNames.end(),
                       [&](const auto& f) { return holds(f.former); });
}

namespace {

bool admits(const json& schema, const std::string& type) {
    if (schema.contains("type")) {
        const auto& t = schema["type"];
        return t == type || (t.is_array() && std::find(t.begin(), t.end(), type) != t.end());
    }
    for (const char* key : {"anyOf", "oneOf"})
        if (schema.contains(key))
            for (const auto& choice : schema[key])
                if (admits(choice, type)) return true;
    return false;
}

void usage(const cb::CommandDescriptor& d, std::ostream& out) {
    const auto dot = d.name.find('.');
    out << "caliper " << d.name.substr(0, dot) << ' ' << d.name.substr(dot + 1)
        << " [--input-json <object>] [--api-token-file <file>] [--async]\n" << d.summary << '\n';
    for (const auto& field : d.args.at("properties").items()) {
        out << "  --" << field.key();
        if (field.value().value("type", json()) == "boolean") out << " | --no-" << field.key();
        else out << (field.value().value("type", json()) == "string" ? " <text>" : " <json>");
        out << "  " << field.value().value("description", "") << '\n';
    }
}

struct Options {
    json args = json::object();
    std::string token_file;
    bool async = false;
};

std::string arguments(const cb::CommandDescriptor& d, const std::vector<std::string>& words, Options& request) {
    const auto& properties = d.args.at("properties");
    bool full = false;
    for (std::size_t i = 2; i < words.size(); ++i) {
        const auto& flag = words[i];
        if (flag == "--async") {
            request.async = true;
            continue;
        }
        if (flag == "--api-token-file") {
            if (++i == words.size() || words[i].empty()) return flag + " needs a file.";
            request.token_file = words[i];
            continue;
        }
        if (full) return "--input-json supplies all command arguments.";
        if (flag == "--input-json") {
            if (!request.args.empty() || ++i == words.size()) return "--input-json needs one complete object.";
            request.args = json::parse(words[i], nullptr, false);
            if (!request.args.is_object()) return "--input-json needs a JSON object.";
            full = true;
            continue;
        }
        if (flag.rfind("--", 0) != 0) return "Expected a command option.";
        const bool negative = flag.rfind("--no-", 0) == 0;
        const auto name = flag.substr(negative ? 5 : 2);
        if (!properties.contains(name)) return "Unknown option " + flag;
        if (request.args.contains(name)) return "Duplicate argument " + name;
        const auto& schema = properties[name];
        if (schema.value("type", json()) == "boolean") {
            request.args[name] = !negative;
            continue;
        }
        if (negative) return "Only a boolean takes --no-" + name;
        if (++i == words.size()) return flag + " needs a value.";
        if (schema.value("type", json()) == "string") {
            request.args[name] = words[i];
        } else {
            auto value = json::parse(words[i], nullptr, false);
            if (value.is_discarded() && admits(schema, "string")) value = words[i];
            if (value.is_discarded()) return flag + " needs a JSON value.";
            request.args[name] = std::move(value);
        }
    }
    return {};
}

cb::CommandResult follow(cb::mcp::AppClient& client, const cb::CommandDescriptor& d,
                         cb::CommandResult answer, std::ostream& err) {
    // A new workspace starts its event sequence again. Resume from its snapshot once.
    const auto read = [&](json& query, const json& snapshot) {
        auto page = client.post("events.wait", query);
        if (query.contains("cursor") && page.error.code == caliper_codes::kEventsOtherSession) {
            query = snapshot;
            return client.post("events.wait", query);
        }
        return page;
    };
    while (!answer.approval.empty()) {
        const auto id = answer.approval;
        err << "Waiting for approval " << id << " in Caliper App.\n";
        // A decision can precede the receipt. Only pending approvals occur in a snapshot.
        const json snapshot = {{"snapshot", true}, {"kinds", {"approval"}}};
        auto query = snapshot;
        for (;;) {
            auto page = read(query, snapshot);
            if (!page.ok) return page;
            const auto& result = page.result();
            if (result.at("lost") != 0) {
                query = snapshot;
                continue;
            }
            bool pending = !query.contains("snapshot");
            for (const auto& e : result.at("events"))
                if (e.value("approval", "") == id) pending = e.at("state") == json(cb::ApprovalState::Requested);
            if (!pending) break;
            query = {{"session", result.at("session")}, {"cursor", result.at("cursor")},
                     {"kinds", {"approval"}}, {"follow", true}};
        }
        auto reply = client.post("approval.result", {{"approval", id}});
        if (!reply.ok) return reply;
        auto parsed = cb::command_result_from_json(reply.result().at("response"));
        if (parsed.error) return cb::CommandResult::failure({}, parsed.error);
        answer = std::move(parsed.result);
    }
    if (!answer.ok || d.job == cb::JobUse::never || !answer.result().contains("job")) return answer;
    const auto job = answer.result().at("job");
    const json snapshot = {{"job", job}, {"snapshot", true}};
    auto query = snapshot;
    for (;;) {
        auto page = read(query, snapshot);
        if (!page.ok) return page;
        const auto& result = page.result();
        if (result.at("lost") != 0) {
            query = snapshot;
            continue;
        }
        const auto& events = result.at("events");
        for (const auto& e : events) {
            // The owner of the job states its end one time, and the end carries the answer.
            const auto end = e.value("end", "");
            if (end.empty()) continue;
            if (end != cb::end_reason_name(cb::EndReason::normal))
                return cb::CommandResult::failure(answer.id, {e.value("code", caliper_codes::kCommandFailed),
                    e.value("reason", "The end reason of the job is " + end + "."), e.value("where", "")});
            if (!e.contains("result"))
                return cb::CommandResult::failure(answer.id, {caliper_codes::kCommandFailed, "The job result is unavailable."});
            return cb::CommandResult::success(answer.id, e["result"]);
        }
        // A job that is not in the tray sends no more events.
        if (events.empty() || events.back().at("state") == json(cb::JobState::Removed))
            return cb::CommandResult::failure(answer.id, {caliper_codes::kCommandFailed, "The job left the tray before its result arrived."});
        query = {{"job", job}, {"session", result.at("session")}, {"cursor", result.at("cursor")}, {"follow", true}};
    }
}

}  // namespace

int run_command(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err) {
    const auto& words = cl.operands;
    const auto prefix = words.front() + ".";
    if (words.size() == 1 || words[1] == "--help" || words[1] == "-h") {
        for (const auto& d : cb::command_table())
            if (d.name.rfind(prefix, 0) == 0) out << d.name.substr(prefix.size()) << "  " << d.brief << '\n';
        return 0;
    }
    const auto* d = cb::find_command_descriptor(cb::current_command_name(prefix + words[1]));
    if (!d) {
        err << "Unknown command " << prefix << words[1] << '\n';
        return 2;
    }
    if (words.size() == 3 && (words[2] == "--help" || words[2] == "-h")) {
        usage(*d, out);
        return 0;
    }
    Options request;
    if (auto why = arguments(*d, words, request); !why.empty()) {
        err << why << '\n';
        return 2;
    }
    const auto fail = [&](const cb::Error& e) { err << e.code << " " << e.message << '\n'; return 1; };
    cb::drop_null_optional_args(d->args, &request.args);
    if (auto error = cb::validate_command_value(d->args, request.args)) return fail(error);
    auto api = cb::mcp::read_api_file(ctx.api_file.empty() ? cb::mcp::default_api_file_path() : ctx.api_file);
    if (api.error) return fail(api.error);
    cb::mcp::AppClientOptions options;
    const char* token = ctx.api_token_env;
    if (!request.token_file.empty() || (token && *token)) {
        std::string why;
        if (request.token_file.empty()) api.endpoint.token = token;
        else if (!caliper_net::read_token_file(request.token_file, &api.endpoint.token, &why))
            return fail({caliper_codes::kCaliperBadApiFile, why});
        if (!cb::mcp::valid_api_token(api.endpoint.token))
            return fail({caliper_codes::kCaliperBadApiFile, "Invalid access token."});
        options.origin = "api";
    }
    options.endpoint = std::move(api.endpoint);
    cb::mcp::AppClient client(std::move(options), [](const std::string&) {});
    try {
        auto answer = client.post(d->name, request.args);
        if (!request.async) answer = follow(client, *d, std::move(answer), err);
        if (!answer.ok) {
            if (!answer.approval.empty()) err << answer.approval << ' ';
            return fail(answer.error);
        }
        out << answer.result().dump() << '\n';
        return 0;
    } catch (const json::exception&) {
        return fail({caliper_codes::kMcpBadResponse, "Invalid command response."});
    }
}

}  // namespace caliper_host
