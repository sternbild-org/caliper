// The demo catalog reads built-in and external demo specifications and resolves their IDs.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace caliper_net { class Json; }

namespace caliper_host {

struct DemoDownloadSpec {
    std::string id;
    std::string title;
    std::string kind;          // "huggingface", "file", "torchvision", etc.
    std::string source_repo;   // Hugging Face repo id or repo-relative path
    std::uint64_t approximate_bytes = 0;
    bool estimate = false;
    std::string size_source;
    std::string license;
    bool gated = false;
};

struct DemoRunSpec {
    std::string id;
    std::vector<std::string> instruments;
    std::string script;
    std::vector<std::string> args;
    std::string params_json = "{}";
    std::string fork_id;
    std::uint64_t fork_step = 0;
    std::string fork_params_json = "{}";
};

struct DemoSpec {
    std::string id;
    std::string example_id;
    std::string title;
    std::string kind;          // "built in" or "external"
    std::string summary;
    std::string bundled_path;
    std::string repository;
    std::string commit;
    std::string caliper_min;
    std::string python_version;
    std::string license;
    std::vector<std::string> install_args;
    std::vector<std::string> python_features;
    std::vector<DemoDownloadSpec> downloads;
    std::string default_instrument;
    std::string launch_unavailable;
    std::vector<DemoRunSpec> runs;
};

// Loads the demo catalog in priority order:
//   1. `override_catalog_path` when non-empty
//   2. CALIPER_DEMO_CATALOG environment variable when non-empty
//   3. <resources_dir>/demos.json when it exists as a regular file
//   4. Compiled-in caliper_demos::kDemos
// Returns true on success. On error, populates `*error` (when non-null) and returns false.
bool load_demo_catalog(std::vector<DemoSpec>* out,
                       std::string* source_out = nullptr,
                       std::string* error = nullptr,
                       const std::string& override_catalog_path = {},
                       const std::string& override_resources_dir = {});

// Matches a demo by either `demo.id` or `demo.example_id`.
const DemoSpec* find_demo_by_id(const std::vector<DemoSpec>& catalog,
                                const std::string& id_or_example_id);

bool parse_demo_string_opt(const caliper_net::Json& obj, const char* key, std::string* dst, std::string* error);
bool parse_demo_string_array_opt(const caliper_net::Json& obj, const char* key,
                                 std::vector<std::string>* dst, std::string* error);
bool is_safe_demo_subpath(const std::string& rel);
bool read_demo_file(const std::filesystem::path& path, std::string* out, std::string* error);

}  // namespace caliper_host
