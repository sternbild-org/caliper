#pragma once
// Helpers for the session tests: a fresh folder under the build tree for each
// test, a safetensors writer (parquet_writer.h writes Parquet), a
// session opener, a command runner that checks results against the table's
// schemas, and a small HTTP client for the stand-in host. Nothing here touches
// a path outside the build folder.
#include "support/builder/format_checks.h"
#include <core/commands/command.h>
#include <core/commands/command_table.h>
#include <core/platform/subprocess.h>
#include <core/commands/schema.h>
#include <core/session/session.h>
#include <core/blueprint/format.h>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>


namespace session_test {

namespace fs = std::filesystem;
using nlohmann::json;

// A new, empty folder <build>/test-tmp/<name>, returned as a canonical path.
inline std::string fresh_dir(const std::string& name) {
    fs::path dir = fs::path(CALIPER_BUILDER_TEST_TMP) / "session" / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    return fs::canonical(dir).string();
}

inline void write_text(const std::string& path, const std::string& text) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

inline std::string read_text(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

inline std::string fixture_path(const std::string& name) {
    return std::string(CALIPER_TEST_SOURCE_ROOT) + "/src/core/blueprint/tests/fixtures/" + name;
}

inline caliper_builder::blueprint::Blueprint parse_fixture(const std::string& name) {
    auto parsed = caliper_builder::blueprint::parse_toml(read_text(fixture_path(name)));
    REQUIRE_MESSAGE(parsed.ok(), name);
    return parsed.blueprint;
}

// The blueprint text of one panel. `bind` is the content of its table.
inline std::string panel_text(const std::string& id, const std::string& kind, const std::string& bind) {
    return "[[panel]]\nid = \"" + id + "\"\nprimitive = \"" + kind + "\"\nbind = { " + bind + " }\n";
}

// Writes a safetensors file of one f32 tensor.
inline void write_safetensors_f32(const std::string& path, const std::string& name, const std::vector<int64_t>& shape,
                                  const std::vector<float>& values) {
    json header;
    header[name] = {{"dtype", "F32"}, {"shape", shape}, {"data_offsets", {0, values.size() * 4}}};
    std::string h = header.dump();
    while (h.size() % 8) h += ' ';
    std::vector<char> bytes(8 + h.size() + values.size() * 4);
    const std::uint64_t n = h.size();
    for (int i = 0; i < 8; ++i) bytes[i] = static_cast<char>((n >> (8 * i)) & 0xFF);
    std::memcpy(bytes.data() + 8, h.data(), h.size());
    if (!values.empty()) std::memcpy(bytes.data() + 8 + h.size(), values.data(), values.size() * 4);
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

inline std::unique_ptr<caliper_builder::Session> open_session(caliper_builder::LuauChecks checks, const std::string& ws, caliper_builder::SessionOptions options = {}) {
    options.registry.check_results = true;  // every result must pass its schema
    auto opened = caliper_builder::Session::open(checks, ws, options);
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.code << ": " << opened.error.message);
    return std::move(opened.session);
}

inline std::unique_ptr<caliper_builder::Session> open_session(const std::string& ws, caliper_builder::SessionOptions options = {}) {
    return open_session(caliper_test::format_checks, ws, std::move(options));
}

inline caliper_builder::CommandResult invoke(caliper_builder::Session& s, const std::string& name, json args = json::object(),
                                             caliper_builder::CommandOrigin origin = caliper_builder::CommandOrigin::ui,
                                             const std::string& group = {}, const std::string& merge_key = {}) {
    caliper_builder::CommandInvocation inv;
    inv.name = name;
    inv.args = std::move(args);
    inv.origin = origin;
    inv.group = group;
    inv.merge_key = merge_key;
    return s.follow_job(s.invoke(std::move(inv)));
}

// Runs a command that must succeed, and returns its result.
inline json ok(caliper_builder::Session& s, const std::string& name, json args = json::object(),
               caliper_builder::CommandOrigin origin = caliper_builder::CommandOrigin::ui, const std::string& group = {}) {
    auto r = invoke(s, name, std::move(args), origin, group);
    INFO(name << ": " << r.error.code << " at " << r.error.where << ": " << r.error.message);
    REQUIRE(r.ok);
    return caliper_builder::command_result_value(r);   // a deferred result written, as a gateway writes it
}

// Runs a command that must fail, and returns its error code.
inline std::string err(caliper_builder::Session& s, const std::string& name, json args = json::object(),
                       caliper_builder::CommandOrigin origin = caliper_builder::CommandOrigin::ui) {
    auto r = invoke(s, name, std::move(args), origin);
    INFO(name << " answered " << (r.ok ? r.result().dump() : r.error.message));
    CHECK_FALSE(r.ok);
    return r.error.code;
}

inline std::set<std::string> keys_of(const json& object) {
    std::set<std::string> out;
    for (const auto& item : object.items()) out.insert(item.key());
    return out;
}

// The fields that the help of panel.data names for one kind of panel, for "control" or for "all panels".
struct PanelFields {
    std::set<std::string> always, optional;
};

inline PanelFields described_panel_fields(const std::string& kind) {
    const auto* command = caliper_builder::find_command_descriptor("panel.data");
    REQUIRE(command);
    const std::string help = command->result.at("properties").at("data").at("description");
    const std::string start = " " + kind + ": ";
    const auto at = help.find(start);
    REQUIRE_MESSAGE(at != std::string::npos, kind);
    const auto from = at + start.size();
    std::istringstream words(help.substr(from, help.find('.', from) - from));
    PanelFields out;
    auto* names = &out.always;
    for (std::string word; words >> word;) {
        if (word.back() == ',') word.pop_back();
        if (word == "optional") names = &out.optional;
        else if (word != "and" && word != "of") names->insert(word);
    }
    return out;
}

// Compares the fields of an answer with the help in both directions.
inline void check_panel_fields(const std::string& kind, const std::set<std::string>& given) {
    const PanelFields own = described_panel_fields(kind);
    for (const std::string& name : own.always) CHECK_MESSAGE(given.count(name), kind << " has no field " << name);
    PanelFields shared;
    if (kind != "control") shared = described_panel_fields("all panels");
    for (const std::string& name : shared.always) CHECK_MESSAGE(given.count(name), kind << " has no field " << name);
    for (const std::string& name : given) {
        const bool named = own.always.count(name) || own.optional.count(name) || shared.always.count(name) ||
                           shared.optional.count(name);
        CHECK_MESSAGE(named, "the help of " << kind << " does not name " << name);
    }
}

}  // namespace session_test
