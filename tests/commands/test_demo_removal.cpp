// Demo removal preserves every file while a session owns a checkpoint.
#include "cli/tests/demo_support.h"
#include "core/workspace/workspace_files.h"
#include "protocol/base/app_paths.h"
#if CALIPER_WITH_BUILDER
#include "protocol/caliper_codes.gen.h"
#include "core/session/session.h"
#include "support/builder/format_checks.h"
#endif

#include <map>

namespace {

struct DemoInstallation {
    TempDir temp{"demo-removal"};
    CliContext context;

    explicit DemoInstallation(bool shared) {
        context.demo_catalog_path = temp.str("catalog.json");
        write_text(context.demo_catalog_path, R"({"schema_version":1,"demos":[{"id":"sample","kind":"external","title":"Sample"}]})");
        context.setup_runtime_dir = temp.str(shared ? "app-data" : "runtime");
        caliper::set_app_data_dir_override(temp.str("app-data"));
        write_text(folder() / "repo/example.py", "print('sample')\n");
        write_text(folder() / "models/model.bin", std::string("model\0bytes", 11));
        fs::create_directories(folder() / "repo/empty");
        write_text(installed_workspace() / "sample.csv", "x\n1\n");
        write_text(workspace() / "sample.csv", "x\n1\n");
    }

    ~DemoInstallation() { caliper::set_app_data_dir_override({}); }
    fs::path folder() const { return fs::path(context.setup_runtime_dir) / "demos/sample"; }
    fs::path installed_workspace() const { return folder() / "workspace"; }
    fs::path workspace() const { return fs::path(caliper::demo_workspaces_root()) / "sample/workspace"; }
    std::vector<fs::path> checkpoints() const { return {folder(), installed_workspace(), workspace()}; }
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
    bool shared = false, direct = false, installed = false;
    SUBCASE("the runtime shares the app data folder") { shared = true; }
    SUBCASE("the app has a separate workspace") {}
    SUBCASE("the app opens the installation directly") { direct = true; }
    SUBCASE("the app opens the workspace in a separate installation") { installed = true; }
    DemoInstallation demo(shared);
    auto workspace = demo.workspace();
    if (direct) workspace = demo.folder();
    if (installed) workspace = demo.installed_workspace();
#if CALIPER_WITH_BUILDER
    auto opened = caliper_builder::Session::open(caliper_test::format_checks, workspace.string());
    REQUIRE_MESSAGE(opened.session, opened.error.message);
#else
    REQUIRE_FALSE(caliper_workspace::ensure_directory(workspace, "session"));
    std::error_code ec;
    caliper_workspace::WorkspaceLock session(workspace, ec, "session", false);
    REQUIRE_MESSAGE(!ec, ec.message());
#endif
    const auto before = contents(demo.folder());
    const auto documents = contents(demo.workspace());
    const auto result = demo.remove();
    CHECK(result.code == 1);
    CHECK(result.out.empty());
    CHECK(result.err == "caliper: an app has demo 'sample' open\n");
    CHECK(contents(demo.folder()) == before);
    CHECK(contents(demo.workspace()) == documents);
}

TEST_CASE("demo removal deletes an installed folder without an open session") {
    bool shared = false, attempt_open = false;
    SUBCASE("the app shares its data folder with the runtime") { shared = true; }
    SUBCASE("the app has a separate workspace") {}
    SUBCASE("a session cannot enter after the checkpoint check") { attempt_open = true; }
    DemoInstallation demo(shared);
    for (const auto& workspace : demo.checkpoints())
        write_text(workspace / "session/.caliper-files.lock", "");
    const auto documents = contents(demo.workspace());
    if (attempt_open) {
        DemoInstallOptions options;
        options.override_catalog_path = demo.context.demo_catalog_path;
        options.override_runtime_dir = demo.context.setup_runtime_dir;
        bool attempted = false;
        options.on_progress = [&](const std::string&) {
            attempted = true;
            for (const auto& workspace : demo.checkpoints()) {
#if CALIPER_WITH_BUILDER
                auto opened = caliper_builder::Session::open(caliper_test::format_checks, workspace.string());
                CHECK_FALSE(opened.session);
                CHECK(opened.error.code == caliper_codes::kSessionStateOwned);
#else
                std::error_code ec;
                caliper_workspace::WorkspaceLock session(workspace, ec, "session", false);
                CHECK(ec == std::errc::resource_unavailable_try_again);
#endif
            }
        };
        std::ostringstream out, err;
        CHECK_MESSAGE(remove_demo("sample", options, out, err) == 0, err.str());
        CHECK(attempted);
    } else {
        const auto result = demo.remove();
        CHECK_MESSAGE(result.code == 0, result.err);
    }
    CHECK_FALSE(fs::exists(demo.folder()));
    if (!shared) CHECK(contents(demo.workspace()) == documents);
}
