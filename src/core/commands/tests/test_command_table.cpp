// Tests of the descriptor table: every command of v0 is there once with a
// well-formed name and its flags; every schema is within the subset, closed
// and described, as strict tools need; each example passes its schema; no
// property is named like a secret; the catalog's own JSON forms pass the
// catalog commands' result schemas; and the checked-in command_table.json is
// exactly command_table_to_json().
#include <core/catalog/catalog.h>
#include <core/catalog/catalog_entry.h>
#include <core/catalog/tensor_sample.h>
#include <core/commands/command_table.h>
#include <core/commands/registry.h>
#include <core/commands/schema.h>

#include "core/commands/tests/agent_exposure.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

using caliper_builder::CommandDescriptor;
using nlohmann::json;
namespace cb = caliper_builder;

namespace {

std::set<std::string> names_where(bool (*pred)(const CommandDescriptor&)) {
    std::set<std::string> out;
    for (const auto& d : cb::command_table())
        if (pred(d)) out.insert(d.name);
    return out;
}

// Every property name in a schema, at any depth.
void property_names(const json& schema, std::set<std::string>& out) {
    if (!schema.is_object()) return;
    if (schema.contains("properties"))
        for (const auto& item : schema["properties"].items()) {
            out.insert(item.key());
            property_names(item.value(), out);
        }
    for (const auto* key : {"anyOf", "oneOf"})
        if (schema.contains(key))
            for (const auto& form : schema[key]) property_names(form, out);
    if (schema.contains("items")) property_names(schema["items"], out);
}

std::vector<std::string> open_paths_of(const std::string& name) {
    std::vector<std::string> paths;
    for (const auto& p : cb::command_table_open_paths())
        if (p.first == name) paths.push_back(p.second);
    return paths;
}

}  // namespace

TEST_CASE("the table builds without faults and holds every command of v0 once") {
    for (const auto& e : cb::command_table_build_errors()) FAIL(e);
    const auto& table = cb::command_table();
    REQUIRE_FALSE(table.empty());
    std::set<std::string> seen;
    for (std::size_t i = 0; i < table.size(); ++i) {
        CHECK(seen.insert(table[i].name).second);
        CHECK(cb::check_command_name(table[i].name).ok());
        CHECK(cb::command_name_from_tool(cb::command_tool_name(table[i].name)) == table[i].name);
        CHECK(cb::find_command_descriptor(table[i].name) == &table[i]);
    }
    CHECK(cb::find_command_descriptor("panel.explode") == nullptr);
}

TEST_CASE("a name that is not a former name stays as it is") {
    CHECK(cb::current_command_name("panel.create") == "panel.create");
    CHECK(cb::current_command_name("no.such_command") == "no.such_command");
    CHECK(cb::current_command_name("") == "");
}

TEST_CASE("every descriptor is sound and its example passes its schema") {
    for (const auto& d : cb::command_table()) {
        CAPTURE(d.name);
        const auto err = cb::check_command_descriptor(d);
        CHECK_MESSAGE(err.ok(), (err.where + ": " + err.message));
        REQUIRE(!d.examples.empty());
        for (const auto& example : d.examples) CHECK(cb::validate_command_value(d.args, example).ok());
    }
}

TEST_CASE("every schema is closed, lists its required properties and describes every property") {
    for (const auto& d : cb::command_table()) {
        CAPTURE(d.name);
        CHECK(cb::check_command_schema(d.args).ok());
        CHECK(cb::check_command_schema(d.result).ok());
        const auto args = cb::check_closed_command_schema(d.args, "args", open_paths_of(d.name));
        CHECK_MESSAGE(args.ok(), (args.where + ": " + args.message));
        const auto result = cb::check_closed_command_schema(d.result, "result", open_paths_of(d.name));
        CHECK_MESSAGE(result.ok(), (result.where + ": " + result.message));
        // A summary is a sentence: check_command_descriptor (command.cpp) refuses
        // an empty one, and it ends with a period.
        REQUIRE_FALSE(d.summary.empty());
        CHECK(d.summary.back() == '.');
    }
    // The blueprint payload is open only at its declared result path.
    const auto* get = cb::find_command_descriptor("blueprint.get");
    REQUIRE(get);
    CHECK(get->result["properties"]["json"]["additionalProperties"] == true);
    CHECK(cb::check_closed_command_schema(get->result, "result").where == "result.json");
}

TEST_CASE("takes_instrument() names the commands that have the argument instrument") {
    for (const auto& d : cb::command_table())
        CHECK_MESSAGE(cb::takes_instrument(d.name) == d.args.at("properties").contains("instrument"), d.name);
}

TEST_CASE("every command has a unique one-sentence brief within the length limit") {
    std::set<std::string> briefs;
    for (const auto& d : cb::command_table()) {
        CAPTURE(d.name);
        REQUIRE_FALSE(d.brief.empty());
        CHECK(cb::command_code_points(d.brief) <= cb::kMaxCommandBriefChars);
        CHECK(d.brief.front() >= 'A');
        CHECK(d.brief.front() <= 'Z');
        CHECK(d.brief.back() == '.');
        CHECK(briefs.insert(d.brief).second);
        if (d.agents)
            CHECK((d.brief.find("approval ID at once") != std::string::npos) == d.needs_approval);
    }
}

TEST_CASE("no command takes or returns a value named like a secret") {
    std::set<std::string> names;
    for (const auto& d : cb::command_table()) {
        property_names(d.args, names);
        property_names(d.result, names);
    }
    for (const auto& n : names) {
        CAPTURE(n);
        // The event key `key` and the control option `keys` name keyboard shortcuts, not secrets.
        if (n == "key" || n == "keys" || n == "positive_token" || n == "negative_token") continue;
        for (const char* bad : {"token", "secret", "password", "api_key", "apikey", "authorization", "key"})
            CHECK(n.find(bad) == std::string::npos);
    }
}

TEST_CASE("the flags follow the design page") {
    CHECK(names_where([](const CommandDescriptor& d) { return d.destructive; }) ==
          std::set<std::string>{"loader.update", "loader.run", "loader.delete", "instrument.save", "instrument.copy", "instrument.rename", "instrument.remove", "piece.remove"});
    CHECK(names_where([](const CommandDescriptor& d) { return d.mutates; }) ==
          std::set<std::string>{"data.import", "loader.create", "loader.update", "loader.run", "loader.delete",
                                "blueprint.new", "blueprint.open", "blueprint.set_text", "source.add", "source.patch",
                                "source.remove", "panel.create", "panel.patch", "panel.remove", "layout.place",
                                "layout.set", "layout.lock", "preview.commit", "instrument.save", "instrument.copy", "instrument.rename", "instrument.remove", "instrument.open", "control.create",
                                "control.patch", "control.remove", "program.create",
                                "program.patch", "program.remove", "history.undo", "history.redo", "state.create",
                                "state.patch", "state.remove", "entity.set", "entity.remove", "annotation.set",
                                "annotation.remove", "camera.save", "piece.save", "piece.copy", "piece.update",
                                "piece.remove", "provenance.approve"});
    CHECK(names_where([](const CommandDescriptor& d) { return d.frame_thread; }) ==
          std::set<std::string>{"app.instruments", "app.launch", "app.detach", "app.stop_instrument", "app.open_tab", "app.decide_save", "blueprint.new", "blueprint.open", "blueprint.get", "blueprint.set_text",
                                "blueprint.validate", "blueprint.check", "source.add", "source.patch", "source.remove", "panel.create",
                                "panel.patch", "panel.remove", "panel.render", "panel.data", "layout.place", "layout.set", "layout.lock",
                                "preview.begin", "preview.diff", "preview.commit", "preview.discard",
                                "instrument.open", "capture.frame", "control.create", "control.patch",
                                "control.remove", "state.create", "state.patch", "state.remove", "state.set",
                                "state.get", "control.set", "annotation.pick", "selection.input", "stroke.input", "selection.set", "selection.get", "entity.set",
                                "entity.remove", "annotation.set", "annotation.remove", "cursor.get", "cursor.set",
                                "cursor.step", "camera.get", "camera.set", "camera.save", "run.state", "run.set_param", "run.action", "run.pause",
                                "run.list", "run.start", "run.fork", "run.stop", "run.logs", "run.eval",
                                "program.create", "program.patch", "program.remove", "program.status",
                                "feature.dictionary", "feature.show", "feature.examples", "trace.run", "trace.status", "trace.read", "patch.sweep", "trace.validate",
                                "piece.show", "piece.save", "program.read", "intervene.points", "intervene.set", "intervene.clear", "intervene.list",
                                "history.undo", "history.redo", "history.list", "chat.get", "chat.send", "chat.cancel",
                                "chat.answer", "page.snapshot"});
    // Every destructive command mutates.
    for (const auto& d : cb::command_table())
        if (d.destructive) CHECK(d.mutates);
}

TEST_CASE("handlers receive whole decimals as integers only at integer arguments") {
    auto check = [](const char* name, const json& expected) {
        CAPTURE(name);
        // Submit each integer in decimal form. Keep number fields such as fill as decimals.
        json fields = expected.flatten();
        for (auto& field : fields)
            if (field.is_number_integer()) field = field.get<double>();
        cb::CommandInvocation inv;
        inv.name = name;
        inv.args = fields.unflatten();
        cb::CommandRegistry registry;
        json seen;
        REQUIRE(registry.add(*cb::find_command_descriptor(name), [&](const cb::CommandContext& ctx) {
            seen = ctx.invocation.args;
            return cb::CommandOutput::ok(json::object());
        }).ok());
        const auto reply = registry.invoke(inv);
        INFO(reply.error.message);
        // JSON equality alone treats 1.0 and 1 as equal.
        CHECK(seen.dump() == expected.dump());
    };
    check("run.logs", {{"run", "train-1"}, {"lines", 1}});
    check("run.pause", {{"op", "step"}, {"count", 1}});
    check("events.wait", {{"job", 1}, {"cursor", 2}, {"limit", 3}});
    check("page.snapshot", {{"cursor_step", 1}});
    check("chat.get", {{"since", 1}});
    check("chat.answer", {{"item", 1}, {"option", "first"}});
    check("blueprint.check", {{"gestures", {{{"op", "wait"}, {"frames", 2}}}}, {"sizes", {{640, 480}}}});
    check("piece.copy", {{"name", "points"}, {"version", 1}});
    check("piece.remove", {{"name", "points"}, {"version", 1}});
    check("intervene.set", {{"point", "blocks.0.attn#3"}, {"from_step", 1}, {"until_step", 2},
                            {"positions", {0, 1}}, {"feature", 2}, {"source_position", 3}});
    const auto& commands = cb::command_table();
    const auto trace = std::find_if(commands.begin(), commands.end(), [](const auto& command) {
        return command.name.rfind("trace.", 0) == 0 && command.args.at("properties").contains("max_edges");
    });
    REQUIRE(trace != commands.end());
    check(trace->name.c_str(), {{"batch_size", 1}, {"max_edges", 2}, {"max_nodes", 3}, {"max_targets", 4},
                                {"max_n_logits", 5}, {"update_interval", 6}, {"request_id", 7}});
    check("run.eval", {{"tag", 1}, {"shape", {1, 1, 1, 2}}, {"values", {1.0, 0.5}},
                       {"expand", {{"occlude", {{"size", 1}, {"stride", 1}, {"fill", 0.0}}}}}});
}

TEST_CASE("a registry of the table refuses unbound commands but checks their arguments first") {
    cb::CommandRegistry registry;
    REQUIRE(registry.add_all(cb::command_table()).ok());
    CHECK(registry.descriptors().size() == cb::command_table().size());
    for (const auto& d : cb::command_table()) {
        CAPTURE(d.name);
        cb::CommandInvocation inv;
        inv.name = d.name;
        inv.args = d.examples.at(0);
        const auto r = registry.invoke(inv);
        if (d.name.rfind("history.", 0) == 0) {
            CHECK((r.ok || r.error.code == "history.nothing_to_undo" || r.error.code == "history.nothing_to_redo"));
        } else {
            CHECK(r.error.code == "command.not_bound");
        }
    }
    cb::CommandInvocation bad;
    bad.name = "catalog.list";
    bad.args = {{"limit", 5000}};
    CHECK(registry.invoke(bad).error.code == "command.invalid_args");
    bad.args = {{"kind", "recording"}};
    CHECK(registry.invoke(bad).error.where == "args.kind");
    bad.name = "panel.patch";
    bad.args = {{"id", "heat"}, {"patch", {{"id", "renamed"}}}};
    CHECK(registry.invoke(bad).error.where == "args.patch.id");
}

TEST_CASE("the catalog's JSON forms pass the catalog commands' result schemas") {
    const auto* describe = cb::find_command_descriptor("catalog.describe");
    const auto* sample = cb::find_command_descriptor("catalog.sample");
    const auto* list = cb::find_command_descriptor("catalog.list");
    REQUIRE((describe && sample && list));

    cb::CatalogEntry e;
    e.kind = cb::CatalogKind::tensor;
    e.name = "attn_weights";
    e.id = "tensor:attn_weights";
    e.title = "attn_weights";
    e.origin.loader = "run42-weights";
    e.origin.file = "model.safetensors";
    e.origin.run = 3;
    e.dtype = cb::CatalogDtype::f32;
    e.shape = std::vector<std::int64_t>{2, 3};
    e.bytes = 24;
    e.wire = true;
    e.updated_at = "2026-11-15T12:00:00Z";
    REQUIRE(cb::validate_catalog_entry(e).ok());
    const json entry = cb::catalog_entry_to_json(e);
    CHECK(cb::validate_command_value(describe->result, json{{"entry", entry}}, "result").ok());
    CHECK(cb::validate_command_value(list->result,
                                     json{{"entries", {entry}}, {"truncated", false}, {"warnings", json::array()}},
                                     "result")
              .ok());

    const float values[6] = {1, 2, 3, 4, 5, 6};
    const auto t = cb::sample_tensor(cb::CatalogDtype::f32, {2, 3}, values, sizeof values);
    REQUIRE(t.error.ok());
    cb::CatalogSample s;
    s.id = e.id;
    s.kind = e.kind;
    s.dtype = e.dtype;
    s.shape = e.shape;
    s.stats = t.stats;
    s.slice = t.slice;
    const auto tensor_check = cb::validate_command_value(sample->job_result, cb::catalog_sample_to_json(s), "result");
    CHECK_MESSAGE(tensor_check.ok(), (tensor_check.where + ": " + tensor_check.message));

    cb::CatalogSample rows;
    rows.id = "table:x";
    rows.kind = cb::CatalogKind::table;
    rows.columns = std::vector<cb::CatalogColumn>{{"step", "BIGINT"}, {"loss", "DOUBLE"}};
    rows.rows = json::array({json::array({1, 0.5}), json::array({2, "nan"})});
    rows.total_rows = 2;
    const auto table_check = cb::validate_command_value(sample->job_result, cb::catalog_sample_to_json(rows), "result");
    CHECK_MESSAGE(table_check.ok(), (table_check.where + ": " + table_check.message));
}

TEST_CASE("command_table.json is exactly the table's JSON, so the sidecar sees the same tools") {
    const std::string path = std::string(CALIPER_TEST_SOURCE_ROOT) + "/src/core/commands/command_table.json";
    std::ifstream in(path, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), "command_table.json is missing; write it with python3 tools/registry/registry.py --write");
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string file = ss.str();
    const std::string expected = cb::command_table_json_text();
    CHECK_MESSAGE(file == expected,
                  "command_table.json differs from the compiled rows; write both with "
                  "python3 tools/registry/registry.py --write");
    CHECK(file.back() == '\n');

    const json body = cb::command_table_to_json();
    CHECK(body["version"] == 0);
    CHECK(body["commands"].size() == cb::command_table().size());
    CHECK(body["commands"][0]["name"] == "app.info");
    for (const auto& c : body["commands"]) {
        const auto* descriptor = cb::find_command_descriptor(c.at("name").get<std::string>());
        REQUIRE(descriptor);
        // The eleven common fields below, plus the job schema or the frame barrier.
        CHECK(c.size() == 11 + !descriptor->job_result.is_null() + descriptor->barrier);
        CHECK(c.value("barrier", false) == (descriptor->name == "capture.frame"));
        if (!descriptor->job_result.is_null()) {
            CHECK(c.at("job_result") == descriptor->job_result);
            CHECK(cb::check_closed_command_schema(descriptor->job_result, "job_result").ok());
        }
        for (const char* k : {"name", "brief", "summary", "args", "result", "examples", "mutates", "destructive",
                              "frame_thread", "agents", "effect"})
            CHECK(c.contains(k));
        const std::string name = c["name"];
        CHECK(c["agents"] == !cb::exposure_test::excluded_from_agents(name));
    }
}

TEST_CASE("a history reply is either one job receipt or one complete move") {
    for (const char* name : {"history.undo", "history.redo"}) {
        const auto* descriptor = cb::find_command_descriptor(name);
        REQUIRE(descriptor);
        const auto accepts = [&](const json& value) {
            return cb::validate_command_value(descriptor->result, value, "result").ok();
        };
        CHECK_FALSE(accepts(json::object()));
        CHECK(accepts({{"job", 1}}));
        json move{{"steps", json::array()}, {"can_undo", false}, {"can_redo", true}};
        CHECK(accepts(move));
        move["job"] = 1;
        CHECK_FALSE(accepts(move));
    }
}

TEST_CASE("M8 command schemas retain inference resources and structured intervention fields") {
    const auto* start = cb::find_command_descriptor("run.start");
    REQUIRE(start);
    CHECK_FALSE(cb::validate_command_value(start->args,{{"kind","inference"},{"model","fixture"},{"dictionary","dict"},{"prompt","AB"}},"args"));
    CHECK(cb::validate_command_value(start->args,{{"kind","inference"},{"model",true}},"args"));
    CHECK(cb::validate_command_value(start->args,{{"kind","inference"},{"prompt",std::string(4097,'x')}},"args"));
    for (const auto* name : {"patch.sweep","trace.validate"}) {
        const auto* descriptor = cb::find_command_descriptor(name);
        REQUIRE(descriptor);
        CHECK(descriptor->effect == cb::CommandEffect::run);
        CHECK_FALSE(cb::validate_command_value(descriptor->args,descriptor->examples.front(),"args"));
    }
}

TEST_CASE("data.query schema supports unbounded cursor paging and silence timeout") {
    const auto* query = cb::find_command_descriptor("data.query");
    REQUIRE(query);
    const json& arg_props = query->args["properties"];
    CHECK(arg_props["limit"]["minimum"] == 1);
    CHECK(arg_props["limit"]["default"] == 1000);
    CHECK_FALSE(arg_props["limit"].contains("maximum"));
    CHECK(arg_props["cursor"]["minimum"] == 0);
    CHECK(arg_props["cursor"]["default"] == 0);
    CHECK(arg_props["timeout_ms"]["minimum"] == 100);
    CHECK(arg_props["timeout_ms"]["default"] == 30000);
    CHECK_FALSE(arg_props["timeout_ms"].contains("maximum"));

    CHECK(cb::validate_command_value(query->args,
                                     json{{"sql", "SELECT 1"}, {"limit", 250000}, {"cursor", 150000}, {"timeout_ms", 120000}},
                                     "args")
              .ok());
    CHECK_FALSE(cb::validate_command_value(query->args, json{{"sql", "SELECT 1"}, {"limit", 0}}, "args").ok());
    CHECK_FALSE(cb::validate_command_value(query->args, json{{"sql", "SELECT 1"}, {"cursor", -1}}, "args").ok());
    CHECK_FALSE(cb::validate_command_value(query->args, json{{"sql", "SELECT 1"}, {"timeout_ms", 50}}, "args").ok());

    const json page = {{"columns", {{{"name", "i"}, {"type", "BIGINT"}}}},
                       {"rows", {{0}, {1}}},
                       {"total_rows", 10},
                       {"next_cursor", 2},
                       {"truncated", true},
                       {"elapsed_ms", 1.5}};
    CHECK(cb::validate_command_value(query->job_result, page, "result").ok());
    json last_page = page;
    last_page["next_cursor"] = nullptr;
    last_page["truncated"] = false;
    CHECK(cb::validate_command_value(query->job_result, last_page, "result").ok());
    json bad_cursor = page;
    bad_cursor["next_cursor"] = -1;
    CHECK_FALSE(cb::validate_command_value(query->job_result, bad_cursor, "result").ok());
}

TEST_CASE("panel.create and panel.patch accept custom ui bind slots and reject invalid values") {
    const auto* create = cb::find_command_descriptor("panel.create");
    const auto* patch = cb::find_command_descriptor("panel.patch");
    REQUIRE(create);
    REQUIRE(patch);

    CHECK(cb::validate_command_value(
              create->args,
              json{{"id", "ctrl"}, {"primitive", "ui"}, {"bind", {{"loss", "metrics.loss"}, {"logits", "probe"}}}},
              "args")
              .ok());
    CHECK(cb::validate_command_value(
              create->args,
              json{{"id", "ctrl"}, {"primitive", "ui"}, {"bind", {{"picked", {{"state", "source_choice"}}}}}},
              "args")
              .ok());
    CHECK_FALSE(cb::validate_command_value(
                    create->args,
                    json{{"id", "ctrl"}, {"primitive", "ui"}, {"bind", {{"loss", 42}}}},
                    "args")
                    .ok());
    CHECK_FALSE(cb::validate_command_value(
                    create->args,
                    json{{"id", "ctrl"}, {"primitive", "ui"}, {"bind", {{"loss", ""}}}},
                    "args")
                    .ok());
    CHECK_FALSE(cb::validate_command_value(
                    create->args,
                    json{{"id", "ctrl"}, {"primitive", "ui"}, {"bind", {{"loss", "BadName"}}}},
                    "args")
                    .ok());

    CHECK(cb::validate_command_value(
              patch->args,
              json{{"id", "ctrl"}, {"patch", {{"bind", {{"loss", "metrics.loss"}, {"logits", "probe"}}}}}},
              "args")
              .ok());
    CHECK(cb::validate_command_value(
              patch->args,
              json{{"id", "ctrl"}, {"patch", {{"bind", {{"loss", nullptr}}}}}},
              "args")
              .ok());
    CHECK_FALSE(cb::validate_command_value(
                    patch->args,
                    json{{"id", "ctrl"}, {"patch", {{"bind", {{"loss", 123}}}}}},
                    "args")
                    .ok());
    CHECK_FALSE(cb::validate_command_value(
                    patch->args,
                    json{{"id", "ctrl"}, {"patch", {{"bind", {{"loss", ""}}}}}},
                    "args")
                    .ok());
}

TEST_CASE("the value count admits each declared list length with its enclosing values") {
    const auto check = [](auto& self, const json& schema, std::size_t ancestors) -> void {
        if (!schema.is_object()) return;
        if (schema.contains("maxItems"))
            CHECK(schema.at("maxItems").get<std::size_t>() <= cb::CommandSchemaLimits::max_value_nodes - ancestors - 1);
        if (schema.contains("properties"))
            for (const auto& field : schema.at("properties")) self(self, field, ancestors + 1);
        for (const char* key : {"items", "additionalProperties"})
            if (schema.contains(key)) self(self, schema.at(key), ancestors + 1);
        for (const char* key : {"anyOf", "oneOf"})
            if (schema.contains(key))
                for (const auto& form : schema.at(key)) self(self, form, ancestors);
    };
    for (const auto& command : cb::command_table()) {
        CAPTURE(command.name);
        check(check, command.args, 0);
        check(check, command.result, 0);
        check(check, command.job_result, 0);
    }
}

TEST_CASE("run.eval counts the argument object and the values list before its numbers") {
    const auto* eval = cb::find_command_descriptor("run.eval");
    REQUIRE(eval != nullptr);
    // The argument object and its list each take one node.
    constexpr auto capacity = cb::CommandSchemaLimits::max_value_nodes - 2;
    json args;
    args["values"] = json::array_t(capacity, 0.0);
    CHECK(cb::measure_command_value(args).ok());
    CHECK(cb::validate_command_value(eval->args, args).ok());

    args["reply"] = "scores";
    CHECK(cb::measure_command_value(args).code == "command.invalid_args");
    args.erase("reply");
    args["values"].push_back(0.0);
    const auto over = cb::validate_command_value(eval->args, args);
    CHECK(over.code == "command.invalid_args");
    CHECK(over.where == "args");
}

TEST_CASE("run.eval schema states that input values and fill use the model input space") {
    constexpr std::string_view kInputSpaceSentence =
        "Values are in model input space: what the training script gives the model after its own normalization.";
    const auto* eval = cb::find_command_descriptor("run.eval");
    REQUIRE(eval != nullptr);
    CHECK(cb::command_code_points(eval->brief) <= cb::kMaxCommandBriefChars);
    CHECK(eval->brief.find("model input space") != std::string::npos);
    CHECK(eval->brief.find("MNIST") == std::string::npos);
    CHECK(eval->brief.find("mnist") == std::string::npos);
    CHECK(eval->summary.find(kInputSpaceSentence) != std::string::npos);
    CHECK(eval->summary.find("MNIST") == std::string::npos);

    const json& props = eval->args.at("properties");
    const std::string values_desc = props.at("values").at("description").get<std::string>();
    const auto& alternatives = props.at("values").at("anyOf");
    const auto object = std::find_if(alternatives.begin(), alternatives.end(),
                                     [](const json& form) { return form.at("type") == "object"; });
    REQUIRE(object != alternatives.end());
    const std::string values_source_desc =
        object->at("properties").at("source").at("description").get<std::string>();
    const std::string source_desc = props.at("source").at("description").get<std::string>();
    const std::string occlude_fill_desc =
        props.at("expand").at("properties").at("occlude").at("properties").at("fill").at("description").get<std::string>();
    const std::string affine_fill_desc =
        props.at("expand").at("properties").at("affine").at("properties").at("fill").at("description").get<std::string>();

    for (const std::string* desc :
         {&values_desc, &values_source_desc, &source_desc, &occlude_fill_desc, &affine_fill_desc}) {
        CHECK(desc->rfind(kInputSpaceSentence, 0) == 0);
        CHECK(desc->find("MNIST") == std::string::npos);
        CHECK(desc->find("mnist") == std::string::npos);
    }
    CHECK(cb::command_table_json_text().find(kInputSpaceSentence) != std::string::npos);
}

TEST_CASE("piece commands accept each tensor type only once per input") {
    for (const char* name : {"piece.check", "piece.update", "program.create"}) {
        CAPTURE(name);
        const auto& schema = cb::find_command_descriptor(name)->args;
        const char* field = std::strcmp(name, "program.create") == 0 ? "inline" : "piece";
        json args = {{field, {{"name", "rows"}, {"inputs", {{{"name", "w"}, {"kind", "tensor"}}}}}}};
        if (schema.at("properties").contains("id")) args["id"] = "rows";
        auto check = [&](const char* dtype) {
            args[field]["inputs"][0]["dtype"] = dtype;
            return cb::validate_command_value(schema, args);
        };
        CHECK(check("f32|i32").ok());
        CHECK(check("u8|u16|i32|u32|f32").ok());
        for (const char* dtype : {"f32|f32", "u8|i32|u8", "u32|u16|f32|u16"}) {
            CAPTURE(dtype);
            const auto result = check(dtype);
            CHECK(result.code == "command.invalid_args");
            CHECK(result.where == std::string("args.") + field + ".inputs[0].dtype");
        }
    }
}
