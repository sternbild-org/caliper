#pragma once
#include "protocol/platform/process.h"
#include "protocol/platform/paths.h"
// Unit and headless UI tests for built-in demo discovery, workspace
// materialization, and start-screen missing-feature offer / launch flow.
#include <doctest/doctest.h>

#include "protocol/base/app_paths.h"
#include "core/workspace/workspace_files.h"
#include "app/builder/demo_files.h"
#include "app/shell/demo_workspace.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "protocol/net/json.h"
#include "protocol/base/sha256.h"
#include "../support/headless_landing_ui.h"
#include "app/pages/landing_screen.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using caliper_host::BuiltInDemo;
using caliper_host::discover_builtin_demos;
using caliper_host::is_valid_demo_id;
using caliper_host::materialize_demo_workspace;

namespace {

struct TempDir {
    fs::path path;

    explicit TempDir(const std::string& name) {
        static std::atomic<unsigned long long> seq{0};
        const auto pid = static_cast<unsigned long>(caliper::platform::process_id());
        const unsigned long long n = ++seq;
        path = fs::temp_directory_path() /
               ("caliper_demo_workspace_tests_" + std::to_string(pid) + "_" + std::to_string(n) + "_" + name);
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    ~TempDir() {
        if (path.empty()) return;
        std::error_code ec;
        if (fs::exists(path, ec) && !ec) {
            for (const auto& entry : fs::recursive_directory_iterator(
                     path, fs::directory_options::skip_permission_denied, ec)) {
                std::error_code st_ec;
                const fs::file_status st = fs::symlink_status(entry.path(), st_ec);
                if (!st_ec && !fs::is_symlink(st)) {
                    std::error_code perm_ec;
                    fs::permissions(entry.path(), fs::perms::owner_write, fs::perm_options::add, perm_ec);
                }
            }
        }
        ec.clear();
        fs::remove_all(path, ec);
    }
};

void set_readonly_0444(const fs::path& p) {
    std::error_code ec;
    fs::permissions(p,
                    fs::perms::owner_read | fs::perms::group_read | fs::perms::others_read,
                    fs::perm_options::replace,
                    ec);
    REQUIRE_FALSE(ec);
}

void write_text_file(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.good());
    out << text;
    out.close();
    REQUIRE(out.good());
}

std::string read_text_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void require_regular_non_symlink(const fs::path& path) {
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(path, ec);
    REQUIRE_FALSE(ec);
    CHECK_FALSE(fs::is_symlink(st));
    CHECK(fs::is_regular_file(st));
}

void check_bundled_digest(const fs::path& workspace, const std::string& rel) {
    const auto text = read_text_file(workspace / ".caliper-bundled-files.json");
    caliper_net::Json files;
    std::string error;
    REQUIRE(caliper_net::Json::parse(text.data(), text.size(), &files, &error));
    const auto bytes = read_text_file(workspace / rel);
    REQUIRE(files.find(rel));
    CHECK(files.find(rel)->as_string() == caliper_host::sha256_hex(bytes.data(), bytes.size()));
    CHECK_FALSE(files.has("user_notes.txt"));
}

BuiltInDemo make_sample_demo() {
    BuiltInDemo d;
    d.id = "mnist";
    d.title = "MNIST";
    d.summary = "Handwritten digit training and live inspection on the published PyTorch MNIST network.";
    d.default_instrument = "class_separation";
    d.python_features = {"examples"};
    d.run_script = "mnist.py";
    d.run_args = {"--mode", "app", "--steps", "400"};
    d.part_names = {"Class Separation"};
    return d;
}

}  // namespace
namespace {

// Two bundles of one demo: the second one no longer has the Morph instrument or its piece version.
struct RetireFixture {
    TempDir tmp;
    fs::path first, second, demos_root, ws;
    BuiltInDemo demo;
    std::vector<std::string> skipped;
    std::vector<std::pair<std::string, std::string>> notes;

    explicit RetireFixture(const std::string& name) : tmp(name) {
        first = tmp.path / "bundle-1";
        second = tmp.path / "bundle-2";
        demos_root = tmp.path / "demos";
        demo.id = "cut";
        ws = demos_root / demo.id / "workspace";
        for (const auto& bundle : {first, second}) {
            write_text_file(bundle / "demo.toml", "caliper_demo = 1\nid = \"cut\"\n");
            write_text_file(bundle / "instruments/keep/keep.caliper.toml", "[instrument]\nname = \"Keep\"\n");
            write_text_file(bundle / "instruments/keep/keep.blueprint.toml", "caliper_blueprint = 4\n# keep\n");
        }
        write_text_file(first / "instruments/morph/morph.caliper.toml", "[instrument]\nname = \"Morph\"\n");
        write_text_file(first / "instruments/morph/morph.blueprint.toml", "caliper_blueprint = 4\n# morph\n");
        write_text_file(first / "pieces/morph_mix/1/morph_mix.piece.toml", "name = \"morph_mix\"\nversion = 1\n");
    }

    bool publish(const fs::path& bundle) {
        demo.source_dir = bundle.string();
        std::string err;
        const bool done = materialize_demo_workspace(
            demo, demos_root.string(), nullptr, &err, [&](const std::string& path) { skipped.push_back(path); },
            [&](const std::string& event, const std::string& detail) { notes.emplace_back(event, detail); });
        INFO(err);
        return done;
    }

};

std::map<std::string, std::string> folder_bytes(const fs::path& folder) {
    std::map<std::string, std::string> files;
    for (const auto& entry : fs::recursive_directory_iterator(folder))
        if (entry.is_regular_file() && entry.path().filename() != ".caliper-files.lock")
            files[entry.path().lexically_relative(folder).generic_string()] = read_text_file(entry.path());
    return files;
}

std::map<std::string, std::string> bundled_list(const fs::path& workspace) {
    const auto text = read_text_file(workspace / ".caliper-bundled-files.json");
    caliper_net::Json list;
    std::string error;
    REQUIRE(caliper_net::Json::parse(text.data(), text.size(), &list, &error));
    std::map<std::string, std::string> files;
    for (const auto& [name, digest] : list.members()) files[name] = digest.as_string();
    return files;
}

bool lists_folder(const std::map<std::string, std::string>& list, const std::string& folder) {
    return std::any_of(list.begin(), list.end(), [&](const auto& item) { return item.first.rfind(folder + "/", 0) == 0; });
}

std::set<std::string> removed_ids(const fs::path& workspace) {
    const auto text = read_text_file(workspace / ".caliper-bundled-files.json");
    caliper_net::Json list;
    REQUIRE(caliper_net::Json::parse(text.data(), text.size(), &list, nullptr));
    std::set<std::string> ids;
    for (const auto& [name, value] : list.members())
        if (name.rfind(".caliper-removed/", 0) == 0) {
            CHECK(value.as_string() == caliper_host::sha256_hex(name.data() + 17, name.size() - 17));
            ids.insert(name.substr(17));
        }
    return ids;
}

using Notes = std::vector<std::pair<std::string, std::string>>;

}  // namespace

namespace {
// Puts the Morph folder of a published first bundle into the staging folder, as a crashed update leaves it.
void stage_morph(RetireFixture& f) {
    fs::create_directories(f.ws / "instruments/.staging");
    fs::rename(f.ws / "instruments/morph", f.ws / "instruments/.staging/caliper-removing-morph");
}
}  // namespace
