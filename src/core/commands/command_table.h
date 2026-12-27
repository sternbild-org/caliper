#pragma once
// The descriptor table: each command with its summary, its argument and
// result schemas, an example of its arguments and its flags, as data with no
// handlers. registry/commands.toml is the source of the table, and
// tools/registry/registry.py writes from it the rows that this module compiles
// (command_rows.gen.h) and the JSON form (command_table.json), which the
// Python sidecar reads. A test keeps the two equal. A registry adds the table
// with CommandRegistry::add_all(command_table()), and the handlers are bound
// later. caliper-mcp links it to list its tools.
//
// The summaries and property descriptions are written for an agent that has
// never seen Caliper. Every object schema is closed (additionalProperties
// false), lists its required properties and describes every property, so the
// schemas serve as strict tools. command_table_open_paths() names the objects
// that stay open. The table is built once, on first use, and is immutable
// afterwards. No function here throws.
#include <core/commands/command.h>

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace caliper_builder {

// Every command, in the order of the rows of registry/commands.toml.
const std::vector<CommandDescriptor>& command_table();

// The descriptor of one command, or null.
const CommandDescriptor* find_command_descriptor(std::string_view name);

// The name of a command now. A row of the table states the names that a
// command had before a rename (former_names.gen.h). Each place where a name
// enters reads it: a request, a direct submission to the queue, a journal
// event, a saved permission rule and a verb of Caliper CLI. Thus all other
// code knows one name per command. Returns `name` itself when it is not a former name.
std::string_view current_command_name(std::string_view name);

// The body of GET /v0/commands: {"version": 0, "commands": [descriptor, ...]}.
nlohmann::json command_table_to_json();

// The text of command_table.json: command_table_to_json() with two-space
// indents, sorted keys and a final newline.
std::string command_table_json_text();

// The argument and result paths that can stay open, as check_closed_command_schema()
// names them, keyed by command: {"blueprint.get", "result.json"}.
std::vector<std::pair<std::string, std::string>> command_table_open_paths();

// Faults found while reading the compiled rows; empty when they are sound.
// The table's test checks it.
const std::vector<std::string>& command_table_build_errors();

}  // namespace caliper_builder
