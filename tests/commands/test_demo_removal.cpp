// Removal and the workspace session must agree on who owns the demo files.
#include "cli/tests/demo_support.h"
#include "core/workspace/workspace_files.h"
#include "protocol/base/app_paths.h"
#include "protocol/caliper_codes.gen.h"
#if CALIPER_WITH_BUILDER
#include "core/session/session.h"
#include "support/builder/format_checks.h"
#endif

#include <map>

namespace {

struct DemoInstallation {
    TempDir temp{"demo-removal"};
    CliContext context;

    explicit DemoInstallation(bool shared = false) {
        context.demo_catalog_path = temp.str("catalog.json");
        write_text(context.demo_catalog_path, R"({"schema_version":1,"demos":[{"id":"sample","kind":"external","title":"Sample"}]})");
        context.setup_runtime_dir = temp.str(shared ? "app-data" : "runtime");
        caliper::set_app_data_dir_override(temp.str("app-data"));
        write_text(folder() / "repo/example.py", "print('sample')\n");
        write_text(folder() / "models/model.bin", std::string("model\0bytes", 11));
        fs::create_directories(folder() / "repo/empty");
    }

    ~DemoInstallation() { caliper::set_app_data_dir_override({}); }
    fs::path folder() const { return fs::path(context.setup_runtime_dir) / "demos/sample"; }
    fs::path workspace() const { return fs::path(caliper::demo_workspaces_root()) / "sample/workspace"; }
    RunResult remove() const { return run_cli({"demo", "remove", "sample"}, context); }
};

auto contents(const fs::path& root) {
    std::map<fs::path, std::string> files;
    REQUIRE(fs::is_directory(root));
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        const auto name = entry.path().lexically_relative(root);
        if (entry.is_directory()) files[name / ""] = {};
        else files[name] = slurp(entry.path());
    }
    return files;
}

}  // namespace

TEST_CASE("demo removal preserves the complete folder of an open session") {
    bool shared = false, direct = false;
    SUBCASE("the app shares its data folder with the runtime") { shared = true; }
    SUBCASE("the app has a separate runtime") {}
    SUBCASE("a session opens the installation directly") { direct = true; }
    DemoInstallation demo(shared);
    const auto workspace = direct ? demo.folder() : demo.workspace();
#if CALIPER_WITH_BUILDER
    auto opened = caliper_builder::Session::open(caliper_test::format_checks, workspace.string());
    REQUIRE_MESSAGE(opened.session, opened.error.message);
#else
    // The builder-free host uses the same checkpoint lock without the session libraries.
    std::error_code ec;
    auto session = caliper_workspace::lock_session(workspace, ec);
    REQUIRE_MESSAGE(!ec, ec.message());
#endif
    write_text(workspace / "sample.csv", "x\n1\n");
    const auto before = contents(demo.folder());
    const auto documents = contents(workspace);
    const auto result = demo.remove();
    CHECK(result.code == 1);
    CHECK(result.out.empty());
    CHECK(result.err == std::string("caliper: ") + caliper_codes::kCommandBusy + ": An app has demo 'sample' open.\n");
    CHECK(contents(demo.folder()) == before);
    CHECK(contents(workspace) == documents);
}

TEST_CASE("demo removal deletes an installed folder without an open session") {
    DemoInstallation demo(true);
    // The files remain on disk after a session releases both handles.
    write_text(demo.folder() / "session/.caliper-files.lock", "");
    write_text(demo.workspace() / "session/.caliper-files.lock", "");
    CHECK(windows_unavailable(parse({"demo", "remove", "sample"})) == nullptr);
    SUBCASE("the command removes an idle demo") {
        const auto result = demo.remove();
        CHECK_MESSAGE(result.code == 0, result.err);
    }
    SUBCASE("a session cannot enter after the checkpoint check") {
        DemoInstallOptions options;
        options.override_catalog_path = demo.context.demo_catalog_path;
        options.override_runtime_dir = demo.context.setup_runtime_dir;
        bool attempted = false;
        options.on_progress = [&](const std::string&) {
            attempted = true;
            std::error_code ec;
            auto session = caliper_workspace::lock_session(demo.workspace(), ec);
            CHECK(ec == std::errc::resource_unavailable_try_again);
        };
        std::ostringstream out, err;
        CHECK_MESSAGE(remove_demo("sample", options, out, err) == 0, err.str());
        CHECK(attempted);
    }
    CHECK_FALSE(fs::exists(demo.folder()));
}
