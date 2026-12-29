// Decode a manifest once and check its fields before the host uses them.
#include "runtime/instrument_host/instrument_manifest.h"
#include "core/commands/input_rows.gen.h"
#include "protocol/caliper_codes.gen.h"

#include <toml++/toml.hpp>

#include <charconv>
#include <cstdint>
#include <optional>
#include <utility>

namespace caliper_host {

bool is_valid_instrument_id(const std::string& id) {
    if (id.empty() || id.size() > 128) return false;
    int seg = 0;   // chars in the current dot-separated segment
    for (char c : id) {
        if (c == '.') {
            if (seg == 0) return false;   // leading dot, "..", or "a..b"
            seg = 0;
            continue;
        }
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                        c == '-';
        if (!ok) return false;            // uppercase, '_', '/', '\\', ...
        seg++;
    }
    return seg > 0;                       // no trailing dot
}

bool is_plain_file_name(const std::string& name) {
    if (name.empty() || name.size() > 255 || name == "." || name == "..") return false;
    for (unsigned char c : name)
        if (c == '/' || c == '\\' || c == ':' || c < 0x20 || c == 0x7F) return false;
    return true;
}

const char* instrument_kind_word(InstrumentKind kind) {
    return kind == InstrumentKind::Blueprint ? "blueprint" : "library";
}

namespace {
namespace fields = caliper_builder::inputs::instrument_manifest;

ManifestResult fail(std::string message, InstrumentKind kind = InstrumentKind::Library,
                    std::string where = {}, std::string code = caliper_codes::kInstrumentBadManifest) {
    ManifestResult result;
    result.manifest.kind = kind;
    result.code = std::move(code);
    result.where = std::move(where);
    result.error = std::move(message);
    return result;
}

std::optional<ManifestResult> check_field(const char* path, const nlohmann::json& value, InstrumentKind kind) {
    auto error = fields::schema().check(path, value);
    if (!error) return std::nullopt;
    return fail(std::move(error.message), kind, std::move(error.where), std::move(error.code));
}

// Keep the original spelling for the descriptor comparison. Only the numeric
// components of a strict x.y.z version enter the schema.
std::optional<ManifestResult> check_version(const char* path, const std::string& version, InstrumentKind kind) {
    const char* next = version.data();
    const char* end = next + version.size();
    uint64_t parts[3]{};
    for (int i = 0; i < 3; ++i) {
        const auto [stop, ec] = std::from_chars(next, end, parts[i]);
        const bool separator = stop != end && *stop == '.';
        if (ec == std::errc::invalid_argument || (i < 2 ? !separator : stop != end))
            return fail(std::string(path) + " is not strict semver x.y.z: " + version, kind, path);
        // A longer decimal also exceeds the component range. The schema
        // supplies the same refusal for both cases.
        if (ec == std::errc::result_out_of_range) parts[i] = UINT64_MAX;
        next = separator ? stop + 1 : stop;
    }
    return check_field(path, {{"major", parts[0]}, {"minor", parts[1]}, {"patch", parts[2]}}, kind);
}

std::optional<ManifestResult> read_min_host(const toml::table& compat, InstrumentManifest& manifest) {
    auto value = compat["min_host"].value<std::string>();
    if (!value) return std::nullopt;
    manifest.min_host = std::move(*value);
    return check_version(fields::kCompatMinHost, manifest.min_host, manifest.kind);
}

// A present key whose value must be a non-empty string.
bool non_empty_string(toml::node_view<toml::node> v, std::string& dst) {
    if (!v.is_string()) return false;
    dst = *v.value<std::string>();
    return !dst.empty();
}
std::vector<std::string> read_array(const toml::table& t, const char* key) {
    std::vector<std::string> out;
    if (auto* arr = t[key].as_array())
        for (auto& e : *arr)
            if (auto s = e.value<std::string>()) out.push_back(*s);
    return out;
}
// The rest of a kind = "blueprint" instrument manifest, after [instrument]'s id, name,
// version, summary and tag (docs/instruments/manifest.md): instrument.blueprint
// is required and is a plain file name; [compat].min_host keeps its meaning;
// the keys that only a library can honour are errors rather than ignored, so
// that a manifest meant for a library is never taken for a kind = "blueprint" instrument.
template <class Fail>
ManifestResult parse_blueprint_kind(const toml::table& root, const toml::table& instrument,
                               ManifestResult& r, const Fail& fail) {
    auto blueprint = instrument["blueprint"];
    if (!blueprint) return fail("manifest missing instrument.blueprint, the blueprint file of a kind = \"blueprint\" instrument");
    const auto file = blueprint.value<std::string>();
    if (!blueprint.is_string() || !file || !is_plain_file_name(*file))
        return fail("instrument.blueprint is not a plain file name in the instrument's folder: " +
                    (file ? *file : std::string("(not a string)")));
    r.manifest.blueprint = *file;

    if (auto compat_node = root["compat"]) {
        const toml::table* compat = compat_node.as_table();
        if (!compat) return fail("[compat] is not a table");
        if (compat->contains("abi_epoch"))
            return fail("compat.abi_epoch does not apply to a kind = \"blueprint\" instrument, which has no library");
        if (compat->contains("torch"))
            return fail("compat.torch does not apply to a kind = \"blueprint\" instrument, which has no library");
        if (auto error = read_min_host(*compat, r.manifest)) return *error;
    }
    if (root.contains("build"))
        return fail("[build] does not apply to a kind = \"blueprint\" instrument, which has no library");
    if (root.contains("services"))
        return fail("[services] does not apply to a kind = \"blueprint\" instrument, which calls no service");
    if (root.contains("data"))
        return fail("[data] does not apply to a kind = \"blueprint\" instrument, which keeps no data of its own");
    r.ok = true;
    return r;
}

ManifestResult parse_manifest(toml::table& root) {
    ManifestResult r;
    auto* instrument = root["instrument"].as_table();
    if (!instrument) return fail("manifest missing [instrument] table");

    // The kind first: every refusal below keeps it, so that the loader lists
    // a broken kind = "blueprint" instrument with its declared kind (ManifestResult).
    std::string kind_error;
    if (auto kind = (*instrument)["kind"]) {
        const auto word = kind.value<std::string>();
        if (!kind.is_string() || !word)
            kind_error = "instrument.kind is not a string";
        else if (*word == "blueprint")
            r.manifest.kind = InstrumentKind::Blueprint;
        else if (*word != "library")
            kind_error = "instrument.kind is not \"library\" or \"blueprint\": " + *word;
    }
    // From here on `fail` is this lambda, which keeps the declared kind.
    const InstrumentKind declared = r.manifest.kind;
    auto fail = [declared](std::string message, std::string where = {}) {
        return caliper_host::fail(std::move(message), declared, std::move(where));
    };

    auto req_str = [&](const char* key, std::string& dst) -> bool {
        if (auto v = (*instrument)[key].value<std::string>()) { dst = *v; return true; }
        return false;
    };
    if (!req_str("id", r.manifest.id) || r.manifest.id.empty())
        return fail("manifest missing instrument.id");
    if (!is_valid_instrument_id(r.manifest.id))
        return fail("instrument.id is not a valid instrument id (lowercase reverse-DNS, "
                    "[a-z0-9.-]): " + r.manifest.id);
    if (!req_str("name", r.manifest.name) || r.manifest.name.empty())
        return fail("manifest missing instrument.name");
    if (!req_str("version", r.manifest.version))
        return fail("manifest missing instrument.version", fields::kInstrumentVersion);
    if (auto error = check_version(fields::kInstrumentVersion, r.manifest.version, declared)) return *error;
    req_str("summary", r.manifest.summary);
    req_str("tag", r.manifest.tag);
    if (!kind_error.empty()) return fail(kind_error);
    if (r.manifest.kind == InstrumentKind::Blueprint) return parse_blueprint_kind(root, *instrument, r, fail);

    auto* compat = root["compat"].as_table();
    if (!compat) return fail("manifest missing [compat].abi_epoch", fields::kCompatAbiEpoch);
    const auto epoch = (*compat)["abi_epoch"].value<int64_t>();
    if (!epoch)
        return fail("manifest missing or invalid [compat].abi_epoch (integer >= 1)", fields::kCompatAbiEpoch);
    if (auto error = check_field(fields::kCompatAbiEpoch, *epoch, declared)) return *error;
    r.manifest.abi_epoch = static_cast<uint32_t>(*epoch);
    if (auto error = read_min_host(*compat, r.manifest)) return *error;
    if (auto torch = (*compat)["torch"]) {
        if (!non_empty_string(torch, r.manifest.torch))
            return fail("compat.torch is not a non-empty string");
    }

    if (auto* services = root["services"].as_table()) {
        r.manifest.required_services = read_array(*services, "required");
        r.manifest.optional_services = read_array(*services, "optional");
    }

    // [build] is written by the build, never by hand. sdk is a record for
    // diagnosis, so a value of the wrong type is ignored rather than refused;
    // ui_stack gates loading, so it must be well formed when present.
    if (auto* build = root["build"].as_table()) {
        if (auto sdk = (*build)["sdk"]; sdk.is_string())
            r.manifest.sdk = *sdk.value<std::string>();
        if (auto ui = (*build)["ui_stack"]) {
            if (!non_empty_string(ui, r.manifest.ui_stack))
                return fail("build.ui_stack is not a non-empty string");
        }
    }

    if (auto* data = root["data"].as_table()) {
        if (auto schema = (*data)["schema"]) {
            const auto* n = schema.as_integer();
            if (!n) return fail("data.schema is not an integer >= 1", fields::kDataSchema);
            const auto value = n->get();
            if (auto error = check_field(fields::kDataSchema, value, declared)) return *error;
            r.manifest.data_schema = static_cast<uint32_t>(value);
        }
    }

    r.ok = true;
    return r;
}

}  // namespace

ManifestResult parse_manifest_text(const std::string& toml_text) {
    try {
        auto root = toml::parse(toml_text);
        return parse_manifest(root);
    } catch (const toml::parse_error& e) {
        return fail(std::string("manifest parse error: ") + e.what());
    }
}

ManifestResult parse_manifest_file(const std::string& path) {
    toml::table root;
    try {
        root = toml::parse_file(path);
    } catch (const toml::parse_error& e) {
        return fail(std::string("manifest parse error: ") + e.what());
    } catch (...) {
        return fail("manifest unreadable: " + path);
    }
    return parse_manifest(root);
}

} // namespace caliper_host
