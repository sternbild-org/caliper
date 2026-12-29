// The demo catalog reads built-in and external demo specifications and resolves their IDs.
#include "cli/demo_catalog.h"

#include "cli/demos_gen.h"
#include "protocol/base/app_paths.h"
#include "protocol/env_gen.h"
#include "protocol/net/json.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <utility>

namespace caliper_host {

namespace fs = std::filesystem;

bool is_safe_demo_subpath(const std::string& rel) {
    if (rel.empty()) return false;
    if (rel.find('\0') != std::string::npos) return false;
    const fs::path p(rel);
    if (p.is_absolute()) return false;
    for (const fs::path& part : p) {
        if (part == "..") return false;
    }
    return true;
}

bool read_demo_file(const fs::path& path, std::string* out, std::string* error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (error) *error = "cannot read " + path.string();
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    if (f.bad()) {
        if (error) *error = "failed reading " + path.string();
        return false;
    }
    *out = ss.str();
    return true;
}

bool parse_demo_string_opt(const caliper_net::Json& obj, const char* key, std::string* dst, std::string* error) {
    const caliper_net::Json* v = obj.find(key);
    if (!v || v->is_null()) return true;
    if (!v->is_string()) {
        if (error) *error = std::string("field '") + key + "' must be a string";
        return false;
    }
    *dst = v->as_string();
    return true;
}

bool parse_demo_string_array_opt(const caliper_net::Json& obj,
                                 const char* key,
                                 std::vector<std::string>* dst,
                                 std::string* error) {
    const caliper_net::Json* v = obj.find(key);
    if (!v || v->is_null()) return true;
    if (!v->is_array()) {
        if (error) *error = std::string("field '") + key + "' must be an array";
        return false;
    }
    for (const caliper_net::Json& item : v->items()) {
        if (!item.is_string()) {
            if (error) *error = std::string("field '") + key + "' items must be strings";
            return false;
        }
        dst->push_back(item.as_string());
    }
    return true;
}

namespace {

std::string safe_str(const char* s) { return s ? std::string(s) : std::string(); }

bool is_safe_demo_id(const std::string& id) {
    if (id.empty() || id[0] == '.') return false;
    for (char c : id) {
        if (c == '/' || c == '\\' || c == '\0' || std::isspace(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    if (id.find("..") != std::string::npos) return false;
    return true;
}

bool parse_demo_runs(const caliper_net::Json& runs, DemoSpec* spec, std::string* error) {
    auto bad = [&] {
        if (error) *error = "invalid launch metadata for demo '" + spec->id + "'";
        return false;
    };
    if (!runs.is_array()) return bad();
    std::set<std::string> ids, instruments;
    for (const auto& item : runs.items()) {
        DemoRunSpec run;
        if (!item.is_object() ||
            !parse_demo_string_opt(item, "id", &run.id, error) ||
            !parse_demo_string_opt(item, "script", &run.script, error) ||
            !parse_demo_string_opt(item, "fork_id", &run.fork_id, error) ||
            !parse_demo_string_array_opt(item, "instruments", &run.instruments, error) ||
            !parse_demo_string_array_opt(item, "args", &run.args, error)) return bad();
        if (!is_safe_demo_id(run.id) || !ids.insert(run.id).second ||
            !is_safe_demo_subpath(run.script) || run.instruments.empty()) return bad();
        for (const auto& id : run.instruments)
            if (!is_safe_demo_id(id) || !instruments.insert(id).second) return bad();
        for (const auto& field : {std::make_pair("params", &run.params_json),
                                  std::make_pair("fork_params", &run.fork_params_json)}) {
            if (const auto* params = item.find(field.first)) {
                if (!params->is_object()) return bad();
                *field.second = params->dump();
            }
        }
        if (const auto* step = item.find("fork_step"))
            if (!step->get_u64(&run.fork_step) || run.fork_step == 0) return bad();
        if (!run.fork_id.empty() && (!is_safe_demo_id(run.fork_id) || !ids.insert(run.fork_id).second || !run.fork_step))
            return bad();
        if (run.fork_step && run.fork_id.empty()) return bad();
        spec->runs.push_back(std::move(run));
    }
    if (!spec->runs.empty() && (!instruments.count(spec->default_instrument) || !spec->launch_unavailable.empty())) return bad();
    return true;
}

bool parse_catalog_json(const std::string& text,
                        const std::string& source_name,
                        std::vector<DemoSpec>* out,
                        std::string* error) {
    caliper_net::Json root;
    std::string parse_err;
    if (!caliper_net::Json::parse(text.data(), text.size(), &root, &parse_err)) {
        if (error) *error = "invalid demo catalog JSON (" + source_name + "): " + parse_err;
        return false;
    }
    if (!root.is_object()) {
        if (error) *error = "demo catalog (" + source_name + ") must be a JSON object";
        return false;
    }
    const caliper_net::Json* sv = root.find("schema_version");
    std::int64_t schema_version = 0;
    if (!sv || !sv->get_i64(&schema_version) || schema_version != 1) {
        if (error) *error = "demo catalog (" + source_name + ") must have integer schema_version 1";
        return false;
    }
    const caliper_net::Json* demos = root.find("demos");
    if (!demos || !demos->is_array()) {
        if (error) *error = "demo catalog (" + source_name + ") must contain a 'demos' array";
        return false;
    }

    std::vector<DemoSpec> parsed;
    std::set<std::string> seen_ids;
    for (size_t i = 0; i < demos->size(); ++i) {
        const caliper_net::Json& item = demos->at(i);
        if (!item.is_object()) {
            if (error) *error = "demo catalog entry #" + std::to_string(i) + " must be an object";
            return false;
        }
        DemoSpec spec;
        std::string field_err;
        if (!parse_demo_string_opt(item, "id", &spec.id, &field_err) ||
            !parse_demo_string_opt(item, "example_id", &spec.example_id, &field_err) ||
            !parse_demo_string_opt(item, "title", &spec.title, &field_err) ||
            !parse_demo_string_opt(item, "kind", &spec.kind, &field_err) ||
            !parse_demo_string_opt(item, "summary", &spec.summary, &field_err) ||
            !parse_demo_string_opt(item, "bundled_path", &spec.bundled_path, &field_err) ||
            !parse_demo_string_opt(item, "repository", &spec.repository, &field_err) ||
            !parse_demo_string_opt(item, "commit", &spec.commit, &field_err) ||
            !parse_demo_string_opt(item, "caliper_min", &spec.caliper_min, &field_err) ||
            !parse_demo_string_opt(item, "python_version", &spec.python_version, &field_err) ||
            !parse_demo_string_opt(item, "license", &spec.license, &field_err) ||
            !parse_demo_string_opt(item, "default_instrument", &spec.default_instrument, &field_err) ||
            !parse_demo_string_opt(item, "launch_unavailable", &spec.launch_unavailable, &field_err) ||
            !parse_demo_string_array_opt(item, "install_args", &spec.install_args, &field_err) ||
            !parse_demo_string_array_opt(item, "python_features", &spec.python_features, &field_err)) {
            if (error) *error = "demo catalog (" + source_name + "): " + field_err;
            return false;
        }
        if (!is_safe_demo_id(spec.id)) {
            if (error) *error = "demo catalog (" + source_name + ") has invalid demo id '" + spec.id + "'";
            return false;
        }
        if (!seen_ids.insert(spec.id).second) {
            if (error) *error = "demo catalog (" + source_name + ") has duplicate demo id '" + spec.id + "'";
            return false;
        }
        if (spec.title.empty()) {
            if (error) *error = "demo catalog entry '" + spec.id + "' is missing title";
            return false;
        }
        if (spec.kind != "built in" && spec.kind != "external") {
            if (error) {
                *error = "demo catalog entry '" + spec.id + "' has invalid kind '" + spec.kind +
                         "' (expected 'built in' or 'external')";
            }
            return false;
        }
        if (const caliper_net::Json* downloads = item.find("downloads")) {
            if (!downloads->is_array()) {
                if (error) *error = "demo '" + spec.id + "' downloads field must be an array";
                return false;
            }
            for (const caliper_net::Json& dl : downloads->items()) {
                if (!dl.is_object()) {
                    if (error) *error = "demo '" + spec.id + "' download entry must be an object";
                    return false;
                }
                DemoDownloadSpec d;
                if (!parse_demo_string_opt(dl, "id", &d.id, &field_err) ||
                    !parse_demo_string_opt(dl, "title", &d.title, &field_err) ||
                    !parse_demo_string_opt(dl, "kind", &d.kind, &field_err) ||
                    !parse_demo_string_opt(dl, "source_repo", &d.source_repo, &field_err) ||
                    !parse_demo_string_opt(dl, "size_source", &d.size_source, &field_err) ||
                    !parse_demo_string_opt(dl, "license", &d.license, &field_err)) {
                    if (error) *error = "demo '" + spec.id + "' download: " + field_err;
                    return false;
                }
                if (const caliper_net::Json* b = dl.find("approximate_bytes")) {
                    std::uint64_t bytes = 0;
                    if (!b->get_u64(&bytes)) {
                        if (error) *error = "demo '" + spec.id + "' download approximate_bytes must be uint64";
                        return false;
                    }
                    d.approximate_bytes = bytes;
                }
                if (const caliper_net::Json* est = dl.find("estimate")) {
                    if (!est->is_bool()) {
                        if (error) *error = "demo '" + spec.id + "' download estimate must be bool";
                        return false;
                    }
                    d.estimate = est->as_bool();
                }
                if (const caliper_net::Json* g = dl.find("gated")) {
                    if (!g->is_bool()) {
                        if (error) *error = "demo '" + spec.id + "' download gated must be bool";
                        return false;
                    }
                    d.gated = g->as_bool();
                }
                spec.downloads.push_back(std::move(d));
            }
        }
        if (const auto* runs = item.find("runs"))
            if (!parse_demo_runs(*runs, &spec, error)) return false;
        parsed.push_back(std::move(spec));
    }

    *out = std::move(parsed);
    return true;
}

std::vector<DemoSpec> load_builtin_demos() {
    std::vector<DemoSpec> out;
    out.reserve(caliper_demos::kDemosCount);
    for (std::size_t i = 0; i < caliper_demos::kDemosCount; ++i) {
        const caliper_demos::DemoDef& src = caliper_demos::kDemos[i];
        DemoSpec spec;
        spec.id = safe_str(src.id);
        spec.example_id = safe_str(src.example_id);
        spec.title = safe_str(src.title);
        spec.kind = safe_str(src.kind);
        spec.summary = safe_str(src.summary);
        spec.bundled_path = safe_str(src.bundled_path);
        spec.repository = safe_str(src.repository);
        spec.commit = safe_str(src.commit);
        spec.caliper_min = safe_str(src.caliper_min);
        spec.python_version = safe_str(src.python_version);
        spec.license = safe_str(src.license);
        spec.default_instrument = safe_str(src.default_instrument);
        spec.launch_unavailable = safe_str(src.launch_unavailable);
        caliper_net::Json runs;
        const std::string raw_runs = safe_str(src.runs_json);
        if (caliper_net::Json::parse(raw_runs.data(), raw_runs.size(), &runs, nullptr)) parse_demo_runs(runs, &spec, nullptr);
        if (src.install_args) {
            for (std::size_t j = 0; j < src.install_args_count; ++j) {
                if (src.install_args[j]) spec.install_args.emplace_back(src.install_args[j]);
            }
        }
        if (src.python_features) {
            for (std::size_t j = 0; j < src.python_features_count; ++j) {
                if (src.python_features[j]) spec.python_features.emplace_back(src.python_features[j]);
            }
        }
        if (src.downloads) {
            for (std::size_t j = 0; j < src.downloads_count; ++j) {
                const caliper_demos::DemoDownloadDef& dsrc = src.downloads[j];
                DemoDownloadSpec d;
                d.id = safe_str(dsrc.id);
                d.title = safe_str(dsrc.title);
                d.kind = safe_str(dsrc.kind);
                d.source_repo = safe_str(dsrc.source_repo);
                d.approximate_bytes = dsrc.approximate_bytes;
                d.estimate = dsrc.estimate;
                d.size_source = safe_str(dsrc.size_source);
                d.license = safe_str(dsrc.license);
                d.gated = dsrc.gated;
                spec.downloads.push_back(std::move(d));
            }
        }
        out.push_back(std::move(spec));
    }
    return out;
}

}  // namespace

bool load_demo_catalog(std::vector<DemoSpec>* out,
                       std::string* source_out,
                       std::string* error,
                       const std::string& override_catalog_path,
                       const std::string& override_resources_dir) {
    if (!out) return false;
    out->clear();

    if (!override_catalog_path.empty()) {
        std::string raw;
        if (!read_demo_file(fs::path(override_catalog_path), &raw, error)) return false;
        if (!parse_catalog_json(raw, override_catalog_path, out, error)) return false;
        if (source_out) *source_out = override_catalog_path;
        return true;
    }

    if (const char* env_path = std::getenv(caliper_env::kDemoCatalog); env_path && *env_path) {
        const std::string path_str(env_path);
        std::string raw;
        if (!read_demo_file(fs::path(path_str), &raw, error)) return false;
        if (!parse_catalog_json(raw, path_str, out, error)) return false;
        if (source_out) *source_out = path_str;
        return true;
    }

    const std::string res_dir =
        override_resources_dir.empty() ? caliper::bundle_resources_dir() : override_resources_dir;
    if (!res_dir.empty()) {
        const fs::path bundled_json = fs::path(res_dir) / "demos.json";
        std::error_code ec;
        if (fs::is_regular_file(bundled_json, ec)) {
            std::string raw;
            if (!read_demo_file(bundled_json, &raw, error)) return false;
            if (!parse_catalog_json(raw, bundled_json.string(), out, error)) return false;
            if (source_out) *source_out = bundled_json.string();
            return true;
        }
    }

    *out = load_builtin_demos();
    if (source_out) *source_out = "built-in";
    return true;
}

const DemoSpec* find_demo_by_id(const std::vector<DemoSpec>& catalog,
                                const std::string& id_or_example_id) {
    for (const DemoSpec& spec : catalog) {
        if (spec.id == id_or_example_id) return &spec;
    }
    for (const DemoSpec& spec : catalog) {
        if (!spec.example_id.empty() && spec.example_id == id_or_example_id) return &spec;
    }
    for (const DemoSpec& spec : catalog) {
        if (!spec.id.empty() && ("ai.caliperapp." + spec.id) == id_or_example_id) return &spec;
    }
    return nullptr;
}

}  // namespace caliper_host
