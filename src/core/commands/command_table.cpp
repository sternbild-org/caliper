#include <core/commands/command_table.h>

#include "core/commands/command_rows.gen.h"
#include "core/commands/former_names.gen.h"

#include <exception>
#include <utility>

namespace caliper_builder {

namespace {

using nlohmann::json;

struct Table {
    std::vector<CommandDescriptor> commands;
    std::vector<std::string> errors;
};

json parse_or_note(const generated::JsonText& text, const std::string& where, std::vector<std::string>& errors) {
    std::string joined;
    for (std::size_t i = 0; i < text.count; ++i) joined += text.pieces[i];
    json v = json::parse(joined, nullptr, false);
    if (v.is_discarded()) errors.push_back(where + " is not valid JSON.");
    return v;
}

// The rows are complete: tools/registry/registry.py put each fragment in its place and
// added each derived text and flag. Thus this function only reads them.
Table build() {
    Table t;
    try {
        for (const generated::CommandRow& row : generated::kCommandRows) {
            CommandDescriptor d;
            d.name = row.name;
            d.brief = row.brief;
            d.summary = row.summary;
            d.args = parse_or_note(row.args, d.name + " args", t.errors);
            d.result = parse_or_note(row.result, d.name + " result", t.errors);
            if (row.job_result.count != 0) d.job_result = parse_or_note(row.job_result, d.name + " job_result", t.errors);
            const json examples = parse_or_note(row.examples, d.name + " examples", t.errors);
            if (examples.is_array()) d.examples.assign(examples.begin(), examples.end());
            d.mutates = row.mutates;
            d.destructive = row.destructive;
            d.frame_thread = row.frame_thread;
            d.agents = row.agents;
            d.needs_approval = row.needs_approval;
            d.barrier = row.barrier;
            d.effect = row.effect;
            d.job = row.job;
            d.claims = row.claims;
            t.commands.push_back(std::move(d));
        }
    } catch (const std::exception& e) {
        t.errors.push_back(std::string("The table could not be built: ") + e.what());
    }
    return t;
}

const Table& table() {
    static const Table t = build();
    return t;
}

}  // namespace

const std::vector<CommandDescriptor>& command_table() { return table().commands; }

const std::vector<std::string>& command_table_build_errors() { return table().errors; }

const CommandDescriptor* find_command_descriptor(std::string_view name) {
    for (const auto& d : command_table())
        if (d.name == name) return &d;
    return nullptr;
}

std::string_view current_command_name(std::string_view name) {
    for (const generated::FormerName& f : generated::kFormerNames)
        if (name == f.former) return f.name;
    return name;
}

json command_table_to_json() {
    json commands = json::array();
    for (const auto& d : command_table()) commands.push_back(command_descriptor_to_json(d));
    return json{{"version", 0}, {"commands", std::move(commands)}};
}

std::string command_table_json_text() {
    return command_table_to_json().dump(2, ' ', false, json::error_handler_t::replace) + "\n";
}

std::vector<std::pair<std::string, std::string>> command_table_open_paths() {
    return {{"blueprint.get", "result.json"}, {"blueprint.get", "result.progress"}, {"panel.create", "args.bind"},
            {"panel.patch", "args.patch.bind"}, {"panel.patch", "result.panel.bind"},
            {"panel.data", "result.data"},
            // Blueprint v4 lets each vendor define the keys in a transform's x table.
            {"source.add", "args.transform[].x"},
            {"source.patch", "args.patch.transform[].x"},
            {"source.patch", "result.source.transform[].x"},
            // The original command descriptor defines the result fields.
            {"approval.result", "result.response.result"},
            {"events.wait", "result.events[].result"},
            {"feature.dictionary", "result.result"}, {"feature.show", "result.result"},
            {"feature.examples", "result.result"}, {"trace.run", "result.result"},
            {"trace.status", "result.result"}, {"trace.read", "result.result"},
            {"patch.sweep", "result.result"}, {"trace.validate", "result.result"},
            {"run.eval", "result.result"}, {"page.snapshot", "result.frame"},
            {"page.snapshot", "result.blueprint.pieces[].files"},
            {"page.snapshot", "result.blueprint.pieces[].error"},
            {"page.snapshot", "result.ink.taken"}};
}

}  // namespace caliper_builder
