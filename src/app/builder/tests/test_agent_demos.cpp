// The demos of the inline chat settings over a local Git repository: the license prompt, the install, update, repair and
// removal, the errors, the stop of the installer at shutdown, and the clicks on the feature and demo buttons.
#include "app/builder/agent_settings.h"
#include "cli/demo_status.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "support/agent_settings_fixture.h"
#include "support/platform/test_proc_posix.h"
#include "support/scoped_env.h"

#include <agent/sidecar/key_store.h>
#include <core/platform/subprocess.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include <sys/types.h>

using namespace caliper_host;
using namespace settings_test;
namespace agent = caliper_builder::agent;
namespace acp = caliper_builder::acp;
using nlohmann::json;

namespace {

std::string find_test_git() {
    for (const char* p : {"/usr/bin/git", "/opt/homebrew/bin/git", "/usr/local/bin/git"}) {
        std::error_code ec;
        if (fs::is_regular_file(p, ec)) return p;
    }
    return "git";
}

std::string run_git_checked(const std::vector<std::string>& args) {
    acp::SpawnOptions o;
    o.argv.push_back(find_test_git());
    o.argv.insert(o.argv.end(), args.begin(), args.end());
    o.inherit_environment = true;
    o.env = {{"GIT_CONFIG_NOSYSTEM", "1"},
             {"GIT_AUTHOR_NAME", "Caliper Test"},
             {"GIT_AUTHOR_EMAIL", "test@caliper.invalid"},
             {"GIT_COMMITTER_NAME", "Caliper Test"},
             {"GIT_COMMITTER_EMAIL", "test@caliper.invalid"}};
    o.env_remove = {"GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE"};
    acp::RunLimits lim;
    lim.timeout_ms = 30000;
    const acp::RunResult r = acp::run_process(o, lim);
    REQUIRE_MESSAGE((r.error.ok() && r.status.success()), r.error.message << " / " << r.err);
    std::string out = r.out;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
    return out;
}

void write_fixture_catalog(const fs::path& path, const fs::path& repo_dir, const std::string& commit,
                           const std::string& caliper_min = "0.6.0") {
    const json cat = {
        {"schema_version", 1},
        {"demos",
         json::array({
             {{"id", "mnist"},
              {"title", "MNIST"},
              {"kind", "built in"},
              {"summary", "Built-in handwritten digit demo."},
              {"bundled_path", "examples/mnist"},
              {"license", "Apache-2.0"},
              {"python_features", {"examples"}},
              {"downloads",
               json::array({{{"id", "mnist-idx"},
                             {"title", "MNIST Dataset"},
                             {"kind", "torchvision"},
                             {"source_repo", "torchvision.datasets.MNIST"},
                             {"approximate_bytes", 66568192ULL},
                             {"estimate", false},
                             {"license", "CC-BY-SA-3.0"}}})}},
             {{"id", "fixture-ext"},
              {"example_id", "ai.caliperapp.fixture-ext"},
              {"title", "Fixture External"},
              {"kind", "external"},
              {"summary", "Local fixture external demo."},
              {"repository", repo_dir.string()},
              {"commit", commit},
              {"caliper_min", caliper_min},
              {"python_version", "3.12"},
              {"license", "Apache-2.0"},
              {"install_args", json::array({"-e", "."})},
              {"downloads",
               json::array({{{"id", "weights"},
                             {"title", "Fixture Weights"},
                             {"kind", "file"},
                             {"source_repo", "weights/model.bin"},
                             {"approximate_bytes", 1200000000ULL},
                             {"estimate", true},
                             {"license", "CC-BY-4.0"}}})}},
         })},
    };
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary | std::ios::trunc) << cat.dump(2) << "\n";
}

}  // namespace

TEST_SUITE_BEGIN("settings");

TEST_CASE("agent settings: Demos layout, all 4 statuses, inline license prompt, install/update/remove, and errors") {
    const std::string dir = tmp_dir("demos-lifecycle");
    const fs::path rt = fs::path(dir) / "rt";
    const fs::path py = rt / "venv" / "bin" / "python";
    const fs::path uv = rt / "bin" / "uv";
    const fs::path repo = fs::path(dir) / "fixture-repo";
    const fs::path catalog = fs::path(dir) / "catalog.json";
    const fs::path uv_gate = fs::path(dir) / "uv.gate";

    // Create local fixture git repo with Commit A.
    fs::create_directories(repo / "weights");
    run_git_checked({"init", repo.string()});
    run_git_checked({"-C", repo.string(), "config", "commit.gpgsign", "false"});
    std::ofstream(repo / "weights" / "model.bin") << "weights-v1\n";
    std::ofstream(repo / "local.txt") << "shipped\n";
    run_git_checked({"-C", repo.string(), "add", "-A"});
    run_git_checked({"-C", repo.string(), "commit", "-m", "Commit A"});
    const std::string commit_a = run_git_checked({"-C", repo.string(), "rev-parse", "HEAD"});
    REQUIRE(commit_a.size() == 40);

    write_fixture_catalog(catalog, repo, commit_a);

    write_executable_script(
        py,
        "#!/bin/sh\n"
        "printf '{\"caliper\":true,\"caliper.agent\":true,\"torch\":true,\"torchvision\":true,\"caliper.finish\":true,"
        "\"transformers\":false,\"transformer_lens\":false,\"sae_lens\":false,\"nnsight\":false,"
        "\"circuit_tracer\":false,\"anywidget\":false}\\n'\n");

    // Offline stub uv: creates <venv>/bin/python on `uv venv` and emits a progress line on `uv pip install`.
    write_executable_script(
        uv,
        "#!/bin/sh\n"
        "if [ \"$1\" = 'venv' ]; then\n"
        "  last=''\n"
        "  for a in \"$@\"; do last=\"$a\"; done\n"
        "  mkdir -p \"$last/bin\"\n"
        "  printf '#!/bin/sh\\nexit 0\\n' > \"$last/bin/python\"\n"
        "  chmod +x \"$last/bin/python\"\n"
        "  exit 0\n"
        "fi\n"
        "printf 'Installing fixture packages...\\n'\n"
        "if [ -f '" + uv_gate.string() + "' ]; then\n"
        "  i=0\n"
        "  while [ -f '" + uv_gate.string() + "' ] && [ $i -lt 500 ]; do\n"
        "    sleep 0.02\n"
        "    i=$((i + 1))\n"
        "  done\n"
        "fi\n"
        "exit 0\n");

    agent::MemoryKeyStore keys;
    std::vector<std::tuple<std::string, std::string, std::string>> logs;
    AgentSettings s;
    AgentSettings::Options o = options_in(dir, &keys);
    o.setup_runtime_dir = rt.string();
    o.demo_catalog_path = catalog.string();
    o.log = [&](const std::string& e, const std::string& obj, const std::string& det) {
        logs.emplace_back(e, obj, det);
    };
    s.start(o);
    REQUIRE(wait_until([&] { return !s.features_busy() && !s.demos_busy(); }, std::chrono::seconds(15)));
    s.frame();

    REQUIRE(s.has_demos());
    REQUIRE(s.demos_state().demos.size() == 2);
    CHECK(s.demo_note().empty());
    CHECK(s.demos_state().demos[0].status == DemoInstallStatus::BuiltIn);
    CHECK(s.demos_state().demos[1].status == DemoInstallStatus::NotInstalled);

    const auto vt = s.visible_text();
    CHECK(contains(vt, "Demos"));
    CHECK(contains(vt, "MNIST"));
    CHECK(contains(vt, "Built in"));
    CHECK(contains(vt, "66.6 MB"));
    CHECK(contains(vt, "Apache-2.0, CC-BY-SA-3.0"));
    CHECK(contains(vt, "Fixture External"));
    CHECK(contains(vt, "External"));
    CHECK(contains(vt, "~1.2 GB"));
    CHECK(contains(vt, "Apache-2.0, CC-BY-4.0"));
    CHECK(contains(vt, "Not installed"));
    CHECK(contains(vt, "Install"));

    // Built-in demo cannot be installed, updated, or removed.
    CHECK_FALSE(s.request_install_demo("mnist"));
    CHECK_FALSE(s.install_demo("mnist"));
    CHECK_FALSE(s.update_demo("mnist"));
    CHECK_FALSE(s.remove_demo("mnist"));

    const WidgetMeasure measure = [](const std::string& t, WidgetFont) { return 8.0f * (float)t.size(); };
    auto check_demos_layout = [&](const AgentSettings& st) {
        for (const auto& size : std::vector<std::pair<float, float>>{{1440, 1180}, {800, 640}}) {
            CAPTURE(size.first);
            CAPTURE(size.second);
            const WidgetRect area{0, 0, size.first, size.second};
            const AgentSettingsLayout L =
                layout_agent_settings(st.layout_input(area), AgentSettingsMetrics::for_text_scale(1.0f), measure);
            CHECK(area.contains(L.window));
            CHECK_FALSE(L.demos_title.empty());
            const WidgetRect box{L.window.x, L.window.y, L.window.w, std::max(L.window.h, L.content_h)};
            std::vector<WidgetRect> rects = {L.demos_title};
            if (!L.demos_note.empty()) rects.push_back(L.demos_note);
            if (!L.demos_progress.empty()) rects.push_back(L.demos_progress);
            for (const DemoRowLayout& dr : L.demo_rows) {
                CHECK_FALSE(dr.label.empty());
                rects.push_back(dr.label);
                if (!dr.status.empty()) rects.push_back(dr.status);
                if (!dr.primary_button.empty()) rects.push_back(dr.primary_button);
                if (!dr.secondary_button.empty()) rects.push_back(dr.secondary_button);
                if (!dr.license_box.empty()) {
                    CHECK(box.contains(dr.license_box));
                    CHECK(dr.license_box.contains(dr.license_text));
                    CHECK(dr.license_box.contains(dr.license_accept));
                    CHECK(dr.license_box.contains(dr.license_cancel));
                    CHECK_FALSE(dr.license_text.overlaps(dr.license_accept));
                    CHECK_FALSE(dr.license_text.overlaps(dr.license_cancel));
                    CHECK_FALSE(dr.license_accept.overlaps(dr.license_cancel));
                    rects.push_back(dr.license_box);
                }
            }
            for (const auto& r : rects) CHECK(box.contains(r));
            for (size_t i = 0; i < rects.size(); ++i)
                for (size_t j = i + 1; j < rects.size(); ++j) CHECK_FALSE(rects[i].overlaps(rects[j]));
            if (!L.feature_labels.empty()) {
                CHECK(L.demos_title.y >= L.feature_labels.back().bottom());
            }
        }
    };
    check_demos_layout(s);

    // Inline license prompt: Install -> Cancel does nothing.
    REQUIRE(s.request_install_demo("fixture-ext"));
    CHECK(s.pending_license_demo_id() == "fixture-ext");
    CHECK(contains(s.visible_text(), "License: Apache-2.0, CC-BY-4.0"));
    CHECK(contains(s.visible_text(), "Accept & Install"));
    CHECK(contains(s.visible_text(), "Cancel"));
    check_demos_layout(s);

    s.cancel_demo_license();
    CHECK(s.pending_license_demo_id().empty());
    CHECK_FALSE(s.demos_busy());
    CHECK_FALSE(fs::exists(rt / "demos" / "fixture-ext"));

    // Inline license prompt: Install -> Accept & Install runs async install with progress.
    std::ofstream(uv_gate) << "1";
    REQUIRE(s.request_install_demo("ai.caliperapp.fixture-ext"));
    CHECK(s.pending_license_demo_id() == "fixture-ext");
    const int rev_before_install = s.revision();
    REQUIRE(s.confirm_install_demo());
    CHECK(s.pending_license_demo_id().empty());
    CHECK(s.demos_busy());
    CHECK(s.active_demo_id() == "fixture-ext");
    CHECK(s.active_demo_verb() == "Installing...");
    CHECK(contains(s.visible_text(), "Installing..."));
    CHECK_FALSE(s.install_feature("notebook"));   // concurrent feature button disabled
    CHECK_FALSE(s.remove_feature("torch"));       // concurrent remove button disabled

    REQUIRE(wait_until([&] {
        s.frame();
        return s.demo_progress().find("Installing fixture packages") != std::string::npos;
    }, std::chrono::seconds(15)));
    CHECK(contains(s.visible_text(), s.demo_progress()));
    check_demos_layout(s);

    fs::remove(uv_gate);
    REQUIRE(wait_until([&] { return !s.demos_busy(); }, std::chrono::seconds(15)));
    s.frame();

    CHECK(s.revision() == rev_before_install + 1);
    CHECK(s.demo_note().empty());
    CHECK(s.demo_progress().empty());
    CHECK(s.active_demo_id().empty());
    REQUIRE(s.demos_state().demos.size() == 2);
    CHECK(s.demos_state().demos[1].status == DemoInstallStatus::Installed);
    CHECK(s.demos_state().demos[1].installed_commit == commit_a);
    CHECK(fs::is_regular_file(rt / "demos" / "fixture-ext" / "demo.json"));
    CHECK(fs::is_regular_file(rt / "demos" / "fixture-ext" / "models" / "weights"));
    CHECK(contains(s.visible_text(), "Installed"));
    CHECK(contains(s.visible_text(), "Remove"));
    check_demos_layout(s);
    REQUIRE_FALSE(logs.empty());
    CHECK(logs.back() == std::make_tuple(std::string("demo"), std::string("Fixture External"),
                                         std::string("installed")));

    // Commit B in repo + updated catalog -> Update available -> Update -> Installed at Commit B.
    std::ofstream(repo / "weights" / "model.bin") << "weights-v2\n";
    run_git_checked({"-C", repo.string(), "add", "-A"});
    run_git_checked({"-C", repo.string(), "commit", "-m", "Commit B"});
    const std::string commit_b = run_git_checked({"-C", repo.string(), "rev-parse", "HEAD"});
    REQUIRE(commit_b != commit_a);
    write_fixture_catalog(catalog, repo, commit_b);

    s.refresh_demos();
    REQUIRE(wait_until([&] { return !s.demos_busy(); }, std::chrono::seconds(15)));
    s.frame();
    CHECK(s.demos_state().demos[1].status == DemoInstallStatus::UpdateAvailable);
    CHECK(contains(s.visible_text(), "Update available"));
    CHECK(contains(s.visible_text(), "Update"));
    CHECK(contains(s.visible_text(), "Remove"));
    check_demos_layout(s);

    REQUIRE(s.update_demo("fixture-ext"));
    CHECK(s.active_demo_verb() == "Updating...");
    CHECK(contains(s.visible_text(), "Updating..."));
    REQUIRE(wait_until([&] { return !s.demos_busy(); }, std::chrono::seconds(15)));
    s.frame();
    CHECK(s.demo_note().empty());
    CHECK(s.demos_state().demos[1].status == DemoInstallStatus::Installed);
    CHECK(s.demos_state().demos[1].installed_commit == commit_b);
    CHECK(read_text((rt / "demos" / "fixture-ext" / "models" / "weights").string()) == "weights-v2\n");
    CHECK(logs.back() == std::make_tuple(std::string("demo"), std::string("Fixture External"),
                                         std::string("updated")));

    // Projects can request repair at the current pin when a launch file is absent.
    const auto installed_repo = rt / "demos" / "fixture-ext" / "repo";
    fs::remove(installed_repo / "weights/model.bin");
    std::ofstream(installed_repo / "local.txt") << "local edit\n";
    REQUIRE(s.update_demo("fixture-ext"));
    REQUIRE(wait_until([&] { return !s.demos_busy(); }, std::chrono::seconds(15)));
    s.frame();
    CHECK(s.demo_note().empty());
    CHECK(read_text((installed_repo / "weights/model.bin").string()) == "weights-v2\n");
    CHECK(read_text((installed_repo / "local.txt").string()) == "local edit\n");

    // Remove external demo -> deletes folder and returns status to Not installed.
    REQUIRE(s.remove_demo("fixture-ext"));
    CHECK(s.active_demo_verb() == "Removing...");
    REQUIRE(wait_until([&] { return !s.demos_busy(); }, std::chrono::seconds(15)));
    s.frame();
    CHECK(s.demo_note().empty());
    CHECK(s.demos_state().demos[1].status == DemoInstallStatus::NotInstalled);
    CHECK_FALSE(fs::exists(rt / "demos" / "fixture-ext"));
    CHECK(logs.back() == std::make_tuple(std::string("demo"), std::string("Fixture External"),
                                         std::string("removed")));

    // Action error note display (caliper_min mismatch).
    write_fixture_catalog(catalog, repo, commit_b, "99.0.0");
    s.refresh_demos();
    REQUIRE(wait_until([&] { return !s.demos_busy(); }, std::chrono::seconds(15)));
    s.frame();
    REQUIRE(s.install_demo("fixture-ext"));
    REQUIRE(wait_until([&] { return !s.demos_busy(); }, std::chrono::seconds(15)));
    s.frame();
    CHECK(s.demo_note().find("99.0.0") != std::string::npos);
    CHECK(contains(s.visible_text(), s.demo_note()));
    check_demos_layout(s);

    // Invalid catalog JSON surfaces catalog error note cleanly.
    std::ofstream(catalog, std::ios::binary | std::ios::trunc) << "{broken json";
    s.refresh_demos();
    REQUIRE(wait_until([&] { return !s.demos_busy(); }, std::chrono::seconds(15)));
    s.frame();
    CHECK(s.has_demos());
    CHECK_FALSE(s.demo_note().empty());
    CHECK(contains(s.visible_text(), s.demo_note()));

    // Missing uv reports Unavailable on external demo and refuses request_install_demo.
    write_fixture_catalog(catalog, repo, commit_b);
    fs::remove(uv);
    {
        const caliper_test::ScopedEnv search_path("PATH", "");
        s.refresh_demos();
        REQUIRE(wait_until([&] { return !s.demos_busy(); }, std::chrono::seconds(15)));
        s.frame();
        CHECK(contains(s.visible_text(), "Unavailable"));
        CHECK_FALSE(s.request_install_demo("fixture-ext"));
        CHECK_FALSE(s.demo_note().empty());
    }
}

TEST_CASE("agent settings: shutdown asks the demo subprocess to stop") {
    const std::string dir = tmp_dir("demos-shutdown");
    const fs::path rt = fs::path(dir) / "rt";
    const fs::path py = rt / "venv" / "bin" / "python";
    const fs::path uv = rt / "bin" / "uv";
    const fs::path repo = fs::path(dir) / "fixture-repo";
    const fs::path catalog = fs::path(dir) / "catalog.json";
    const fs::path pid_file = rt / "uv-demo.pid";

    fs::create_directories(repo / "weights");
    run_git_checked({"init", repo.string()});
    run_git_checked({"-C", repo.string(), "config", "commit.gpgsign", "false"});
    std::ofstream(repo / "weights" / "model.bin") << "weights\n";
    run_git_checked({"-C", repo.string(), "add", "-A"});
    run_git_checked({"-C", repo.string(), "commit", "-m", "Init"});
    const std::string commit = run_git_checked({"-C", repo.string(), "rev-parse", "HEAD"});
    write_fixture_catalog(catalog, repo, commit);

    write_executable_script(
        py,
        "#!/bin/sh\n"
        "printf '{\"caliper\":true,\"caliper.agent\":true,\"torch\":false,\"torchvision\":false,\"caliper.finish\":false,"
        "\"transformers\":false,\"transformer_lens\":false,\"sae_lens\":false,\"nnsight\":false,"
        "\"circuit_tracer\":false,\"anywidget\":false}\\n'\n");

    install_child(uv, pid_file);

    agent::MemoryKeyStore keys;
    AgentSettings s;
    AgentSettings::Options o = options_in(dir, &keys);
    o.setup_runtime_dir = rt.string();
    o.demo_catalog_path = catalog.string();
    s.start(o);
    while (s.features_busy() || s.demos_busy()) s.frame();
    s.frame();
    REQUIRE(s.has_demos());

    REQUIRE(s.install_demo("fixture-ext"));
    const long pid = std::stol(caliper_test::read_line(pid_file.string()));
    REQUIRE(alive(pid));
    s.shutdown();
    CHECK_FALSE(s.demos_busy());
    CHECK(s.active_demo_id().empty());

    CHECK_FALSE(alive(pid));
    CHECK(read_text(pid_file.string() + ".end") == "stopped");
    caliper_test::end_child((pid_t)pid);   // only a failed check leaves it
}

TEST_CASE("agent settings: ImGui clicks drive Python feature Remove and Demos inline license prompt") {
    const std::string dir = tmp_dir("demos-imgui-clicks");
    const fs::path rt = fs::path(dir) / "rt";
    const fs::path py = rt / "venv" / "bin" / "python";
    const fs::path uv = rt / "bin" / "uv";
    const fs::path repo = fs::path(dir) / "fixture-repo";
    const fs::path catalog = fs::path(dir) / "catalog.json";
    const fs::path tv_flag = rt / "torchvision.installed";

    fs::create_directories(rt);
    std::ofstream(tv_flag) << "1";
    fs::create_directories(repo / "weights");
    run_git_checked({"init", repo.string()});
    run_git_checked({"-C", repo.string(), "config", "commit.gpgsign", "false"});
    std::ofstream(repo / "weights" / "model.bin") << "weights\n";
    run_git_checked({"-C", repo.string(), "add", "-A"});
    run_git_checked({"-C", repo.string(), "commit", "-m", "Init"});
    const std::string commit = run_git_checked({"-C", repo.string(), "rev-parse", "HEAD"});
    write_fixture_catalog(catalog, repo, commit);

    write_executable_script(
        py,
        "#!/bin/sh\n"
        "tv=false; [ -f '" + tv_flag.string() + "' ] && tv=true\n"
        "printf '{\"caliper\":true,\"caliper.agent\":true,\"torch\":true,\"torchvision\":%s,\"caliper.finish\":%s,"
        "\"transformers\":false,\"transformer_lens\":false,\"sae_lens\":false,\"nnsight\":false,"
        "\"circuit_tracer\":false,\"anywidget\":false}\\n' \"$tv\" \"$tv\"\n");
    write_executable_script(
        uv,
        "#!/bin/sh\n"
        "if [ \"$1\" = 'venv' ]; then\n"
        "  last=''; for a in \"$@\"; do last=\"$a\"; done\n"
        "  mkdir -p \"$last/bin\"\n"
        "  printf '#!/bin/sh\\nexit 0\\n' > \"$last/bin/python\"\n"
        "  chmod +x \"$last/bin/python\"\n"
        "  exit 0\n"
        "fi\n"
        "for a in \"$@\"; do [ \"$a\" = 'torchvision' ] && rm -f '" + tv_flag.string() + "'; done\n"
        "exit 0\n");

    agent::MemoryKeyStore keys;
    AgentSettings s;
    AgentSettings::Options o = options_in(dir, &keys);
    o.setup_runtime_dir = rt.string();
    o.demo_catalog_path = catalog.string();
    s.start(o);
    s.set_open(true);
    s.choose_preset("anthropic");
    REQUIRE(wait_until([&] { return !s.features_busy() && !s.demos_busy(); }, std::chrono::seconds(15)));
    s.frame();

    ImGuiContext* ctx = ImGui::CreateContext();
    struct CtxGuard {
        ImGuiContext* c;
        ~CtxGuard() { ImGui::DestroyContext(c); }
    } guard{ctx};
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    constexpr float kW = 1440.0f, kH = 1180.0f;
    io.DisplaySize = ImVec2(kW, kH);
    io.DeltaTime = 1.0f / 60.0f;
    BlueprintLook look;

    auto draw_once = [&] {
        ImGui::NewFrame();
        s.draw(0.0f, 0.0f, kW, kH, look);
        ImGui::Render();
        for (ImTextureData* tex : ImGui::GetPlatformIO().Textures) {
            if (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates) {
                tex->SetTexID((ImTextureID)(intptr_t)1);
                tex->SetStatus(ImTextureStatus_OK);
            } else if (tex->Status == ImTextureStatus_WantDestroy) {
                tex->SetTexID(ImTextureID_Invalid);
                tex->SetStatus(ImTextureStatus_Destroyed);
            }
        }
    };
    auto measure = [&look](const std::string& t, WidgetFont f) {
        ImFont* font = f == WidgetFont::mono ? look.mono : look.ui;
        if (!font) font = ImGui::GetFont();
        const float sz = f == WidgetFont::mono ? look.mono_size : look.ui_size;
        return font->CalcTextSizeA(sz, FLT_MAX, 0.0f, t.c_str()).x;
    };
    auto current_layout = [&] {
        return layout_agent_settings(s.layout_input({0.0f, 0.0f, kW, kH}),
                                     AgentSettingsMetrics::for_text_scale(look.text_scale), measure);
    };
    auto click_rect = [&](const WidgetRect& r) {
        REQUIRE_FALSE(r.empty());
        const float cx = r.x + r.w * 0.5f;
        const float cy = r.y + r.h * 0.5f;
        io.AddMousePosEvent(cx, cy);
        draw_once();
        io.AddMouseButtonEvent(0, true);
        draw_once();
        io.AddMouseButtonEvent(0, false);
        draw_once();
    };

    // Initial frame so fonts/window are ready.
    draw_once();

    // 1. Click Remove on Examples (feature row 1).
    {
        const AgentSettingsLayout lay = current_layout();
        REQUIRE(lay.feature_secondary_buttons.size() == 4);
        REQUIRE_FALSE(lay.feature_secondary_buttons[1].empty());
        click_rect(lay.feature_secondary_buttons[1]);
        CHECK(s.removing_feature() == "examples");
        REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
        s.frame();
        CHECK_FALSE(s.python_features()[1].installed);
    }

    // 2. Click Install on Fixture External -> opens inline license prompt -> click Cancel -> stays NotInstalled.
    {
        const AgentSettingsLayout lay = current_layout();
        REQUIRE(lay.demo_rows.size() == 2);
        click_rect(lay.demo_rows[1].primary_button);
        CHECK(s.pending_license_demo_id() == "fixture-ext");

        const AgentSettingsLayout lay_prompt = current_layout();
        click_rect(lay_prompt.demo_rows[1].license_cancel);
        CHECK(s.pending_license_demo_id().empty());
        CHECK_FALSE(s.demos_busy());
        CHECK_FALSE(fs::exists(rt / "demos" / "fixture-ext"));
    }

    // 3. Click Install -> click Accept & Install -> installs fixture demo -> click Remove -> removes it.
    {
        const AgentSettingsLayout lay = current_layout();
        click_rect(lay.demo_rows[1].primary_button);
        REQUIRE(s.pending_license_demo_id() == "fixture-ext");

        const AgentSettingsLayout lay_prompt = current_layout();
        click_rect(lay_prompt.demo_rows[1].license_accept);
        CHECK(s.pending_license_demo_id().empty());
        REQUIRE(wait_until([&] { return !s.demos_busy(); }, std::chrono::seconds(15)));
        s.frame();
        CHECK(s.demos_state().demos[1].status == DemoInstallStatus::Installed);

        const AgentSettingsLayout lay_installed = current_layout();
        click_rect(lay_installed.demo_rows[1].secondary_button);
        REQUIRE(wait_until([&] { return !s.demos_busy(); }, std::chrono::seconds(15)));
        s.frame();
        CHECK(s.demos_state().demos[1].status == DemoInstallStatus::NotInstalled);
    }
}

TEST_SUITE_END();
