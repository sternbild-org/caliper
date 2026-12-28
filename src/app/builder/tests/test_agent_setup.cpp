// First-Launch Setup and the Python features of the inline chat settings: the offer, the installs and removals through
// the setup scripts, the refusals beside a running step, and the stop of the installer at shutdown.
#include "app/builder/agent_settings.h"
#include "cli/cli_setup.h"
#include "support/agent_settings_fixture.h"
#include "support/platform/test_proc_posix.h"
#include "support/scoped_env.h"

#include <agent/sidecar/key_store.h>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <sys/types.h>

using namespace caliper_host;
using namespace settings_test;
namespace agent = caliper_builder::agent;
using nlohmann::json;

TEST_SUITE_BEGIN("settings");

TEST_CASE("agent settings: default options hide Python Features without probing") {
    const std::string dir = tmp_dir("python-features-default");
    agent::MemoryKeyStore keys;
    AgentSettings s;
    s.start(options_in(dir, &keys));
    CHECK_FALSE(s.has_setup_controls());
    CHECK_FALSE(s.has_python_features());
    CHECK_FALSE(s.has_first_launch_offer());
    CHECK(s.first_launch_visible_text().empty());
    CHECK_FALSE(s.features_busy());
    CHECK(s.python_features().empty());
    CHECK(s.installing_step().empty());
    CHECK(s.installing_feature().empty());
    CHECK(s.removing_feature().empty());
    CHECK(s.feature_note().empty());
    CHECK_FALSE(s.has_demos());
    CHECK_FALSE(s.demos_busy());
    CHECK(s.demos_state().demos.empty());
    CHECK(s.active_demo_id().empty());
    CHECK(s.active_demo_verb().empty());
    CHECK(s.demo_progress().empty());
    CHECK(s.demo_note().empty());
    CHECK(s.pending_license_demo_id().empty());
    CHECK_FALSE(contains(s.visible_text(), "Python Features"));
    CHECK_FALSE(contains(s.visible_text(), "Command Line & Python"));
    CHECK_FALSE(contains(s.visible_text(), "Demos"));
    const AgentSettingsLayoutInput in = s.layout_input({0, 0, 1280, 800});
    CHECK(in.feature_titles.empty());
    CHECK(in.feature_actions.empty());
    CHECK_FALSE(in.show_demos);
    CHECK(in.demos.empty());
    const WidgetMeasure measure = [](const std::string& t, WidgetFont) { return 8.0f * (float)t.size(); };
    const AgentSettingsLayout lay =
        layout_agent_settings(in, AgentSettingsMetrics::for_text_scale(1.0f), measure);
    CHECK(lay.features_title.empty());
    CHECK(lay.feature_labels.empty());
    CHECK(lay.feature_buttons.empty());
    CHECK(lay.feature_secondary_buttons.empty());
    CHECK(lay.demos_title.empty());
    CHECK(lay.demo_rows.empty());
    CHECK_FALSE(s.install_feature("torch"));
    CHECK_FALSE(s.remove_feature("torch"));
    CHECK_FALSE(s.install_cli());
    CHECK_FALSE(s.install_runtime());
    CHECK_FALSE(s.request_install_demo("circuit-trace"));
    CHECK_FALSE(s.install_demo("circuit-trace"));
    CHECK_FALSE(s.update_demo("circuit-trace"));
    CHECK_FALSE(s.remove_demo("circuit-trace"));
}

TEST_CASE("agent settings: Python Features probe, layout, install success and failure") {
    const std::string dir = tmp_dir("python-features");
    const fs::path rt = fs::path(dir) / "rt";
    const fs::path py = rt / "venv" / "bin" / "python";
    const fs::path uv = rt / "bin" / "uv";
    const fs::path torch_flag = rt / "torch.installed";
    const fs::path uv_log = rt / "uv-invoked.txt";

    write_executable_script(
        py,
        "#!/bin/sh\n"
        "if [ -f '" + torch_flag.string() + "' ]; then\n"
        "  printf '{\"caliper\":true,\"caliper.agent\":true,\"torch\":true,\"torchvision\":false,\"caliper.finish\":false,"
        "\"transformers\":false,\"transformer_lens\":false,\"sae_lens\":false,\"nnsight\":false,"
        "\"circuit_tracer\":false,\"anywidget\":false}\\n'\n"
        "else\n"
        "  printf '{\"caliper\":true,\"caliper.agent\":true,\"torch\":false,\"torchvision\":false,\"caliper.finish\":false,"
        "\"transformers\":false,\"transformer_lens\":false,\"sae_lens\":false,\"nnsight\":false,"
        "\"circuit_tracer\":false,\"anywidget\":false}\\n'\n"
        "fi\n");

    write_executable_script(
        uv,
        "#!/bin/sh\n"
        "{\n"
        "  printf 'ARGS:%s\\n' \"$*\"\n"
        "  printf 'UV_PYTHON_INSTALL_DIR=%s\\n' \"$UV_PYTHON_INSTALL_DIR\"\n"
        "} > '" + uv_log.string() + "'\n"
        // Match package arguments. The Python path can contain "notorch".
        "for arg do\n"
        "case \"$arg\" in\n"
        "  torch|torch'>'*)\n"
        "    : > '" + torch_flag.string() + "'\n"
        "    exit 0\n"
        "    ;;\n"
        "  anywidget|notebook)\n"
        "    printf 'network error: offline\\n' >&2\n"
        "    exit 1\n"
        "    ;;\n"
        "esac\n"
        "done\n"
        "exit 0\n");

    agent::MemoryKeyStore keys;
    std::vector<std::tuple<std::string, std::string, std::string>> logs;
    AgentSettings s;
    AgentSettings::Options o = options_in(dir, &keys);
    o.setup_runtime_dir = rt.string();
    o.log = [&](const std::string& e, const std::string& obj, const std::string& det) {
        logs.emplace_back(e, obj, det);
    };
    s.start(o);

    REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
    s.frame();

    REQUIRE(s.has_python_features());
    REQUIRE(s.python_features().size() == 4);
    CHECK(s.feature_note().empty());
    for (const auto& f : s.python_features()) CHECK_FALSE(f.installed);

    const std::vector<std::string> text_before = s.visible_text();
    CHECK(contains(text_before, "Python Features"));
    CHECK(contains(text_before, "PyTorch"));
    CHECK(contains(text_before, "Install"));

    // Verify layout at 1280x800 and 800x600: well-formed, inside bounds, non-overlapping.
    const WidgetMeasure measure = [](const std::string& t, WidgetFont) { return 8.0f * (float)t.size(); };
    for (const auto& size : std::vector<std::pair<float, float>>{{1280, 800}, {800, 600}}) {
        const float w = size.first, h = size.second;
        CAPTURE(w);
        CAPTURE(h);
        const WidgetRect area{0, 0, w, h};
        const AgentSettingsLayoutInput in = s.layout_input(area);
        REQUIRE(in.feature_titles.size() == 4);
        REQUIRE(in.feature_actions.size() == 4);
        const AgentSettingsLayout L =
            layout_agent_settings(in, AgentSettingsMetrics::for_text_scale(1.0f), measure);
        CHECK(area.contains(L.window));
        CHECK_FALSE(L.features_title.empty());
        REQUIRE(L.feature_labels.size() == 4);
        REQUIRE(L.feature_buttons.size() == 4);

        const WidgetRect content_box{L.window.x, L.window.y, L.window.w, std::max(L.window.h, L.content_h)};
        std::vector<WidgetRect> feature_rects = {L.features_title};
        for (size_t i = 0; i < 4; ++i) {
            CHECK(L.feature_labels[i].w > 0.0f);
            CHECK(L.feature_labels[i].h > 0.0f);
            CHECK(L.feature_buttons[i].w > 0.0f);
            CHECK(L.feature_buttons[i].h > 0.0f);
            feature_rects.push_back(L.feature_labels[i]);
            feature_rects.push_back(L.feature_buttons[i]);
        }
        for (const auto& r : feature_rects) {
            CHECK(r.x >= L.window.x);
            CHECK(r.right() <= L.window.right() + 0.01f);
            CHECK(content_box.contains(r));
            if (L.content_h <= L.window.h + 0.01f) CHECK(L.window.contains(r));
        }
        for (size_t i = 0; i < feature_rects.size(); ++i) {
            for (size_t j = i + 1; j < feature_rects.size(); ++j) {
                CHECK_FALSE(feature_rects[i].overlaps(feature_rects[j]));
            }
        }
        // Features sit below the capabilities block and never overlap Probe.
        CHECK(L.features_title.y >= L.probe.bottom());
    }

    // Install torch: succeeds, updates status atomically, and passes expected args + env to uv.
    const int rev_before_torch = s.revision();
    REQUIRE(s.install_feature("torch"));
    CHECK(s.installing_feature() == "torch");
    CHECK(contains(s.visible_text(), "Installing..."));
    CHECK_FALSE(s.install_feature("notebook"));   // busy while installing
    REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
    s.frame();

    CHECK(s.revision() == rev_before_torch + 1);
    CHECK(s.installing_feature().empty());
    CHECK(s.feature_note().empty());
    bool torch_installed = false;
    for (const auto& f : s.python_features()) {
        if (f.id == "torch") torch_installed = f.installed;
    }
    CHECK(torch_installed);
    CHECK(contains(s.visible_text(), "Installed"));
    CHECK_FALSE(s.install_feature("torch"));   // already installed

    const std::string invoked = read_text(uv_log.string());
    CHECK(invoked.find("pip install --python " + py.string()) != std::string::npos);
    CHECK(invoked.find("pip install --python " + py.string() + " --compile-bytecode") != std::string::npos);
    CHECK(invoked.find("UV_PYTHON_INSTALL_DIR=" + (rt / "python").string()) != std::string::npos);
    REQUIRE_FALSE(logs.empty());
    CHECK(logs.back() == std::make_tuple(std::string("python feature"), std::string("PyTorch"),
                                         std::string("installed")));

    // Install notebook: fails with stderr message, records feature_note_, stays uninstalled.
    const int rev_before_nb = s.revision();
    REQUIRE(s.install_feature("notebook"));
    REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
    s.frame();

    CHECK(s.revision() == rev_before_nb + 1);
    CHECK(s.installing_feature().empty());
    CHECK(s.feature_note().find("network error: offline") != std::string::npos);
    CHECK(contains(s.visible_text(), s.feature_note()));
    bool nb_installed = false;
    for (const auto& f : s.python_features()) {
        if (f.id == "notebook") nb_installed = f.installed;
    }
    CHECK_FALSE(nb_installed);
    CHECK(logs.back() == std::make_tuple(std::string("python feature"), std::string("Notebook Widgets"),
                                         s.feature_note()));

    // Missing uv binary reports Unavailable and refuses install cleanly.
    {
        fs::remove(uv);
        const caliper_test::ScopedEnv search_path("PATH", "");
        s.refresh_features();
        REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
        s.frame();
        CHECK(s.has_python_features());
        CHECK(contains(s.visible_text(), "Unavailable"));
        CHECK_FALSE(s.install_feature("notebook"));
        CHECK_FALSE(s.feature_note().empty());
    }
}

TEST_CASE("agent settings: shutdown asks the feature install to stop") {
    const std::string dir = tmp_dir("python-features-shutdown");
    const fs::path rt = fs::path(dir) / "rt";
    const fs::path py = rt / "venv" / "bin" / "python";
    const fs::path uv = rt / "bin" / "uv";
    const fs::path pid_file = rt / "uv.pid";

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
    s.start(o);
    while (s.features_busy() || s.demos_busy()) s.frame();
    s.frame();
    REQUIRE(s.has_python_features());

    REQUIRE(s.install_feature("torch"));
    const long pid = std::stol(caliper_test::read_line(pid_file.string()));
    REQUIRE(alive(pid));
    s.shutdown();
    CHECK_FALSE(s.features_busy());
    CHECK(s.installing_feature().empty());

    CHECK_FALSE(alive(pid));
    CHECK(read_text(pid_file.string() + ".end") == "stopped");
    caliper_test::end_child((pid_t)pid);   // only a failed check leaves it
}

TEST_CASE("agent settings: First-Launch Setup offer, skip persistence, installer flow, and feature unlock") {
    const std::string dir = tmp_dir("first-launch-setup");
    const fs::path rt = fs::path(dir) / "rt";
    const fs::path home = fs::path(dir) / "home";
    const fs::path first_launch_file = fs::path(dir) / "first-launch.json";
    const fs::path installer = fs::path(dir) / "Resources" / "install.sh";
    const fs::path dummy_app_bin = fs::path(dir) / "MacOS" / "caliper";
    const fs::path install_log = fs::path(dir) / "installer.log";
    const fs::path examples_flag = rt / "examples.installed";
    const fs::path fail_flag = fs::path(dir) / "fail-next";

    fs::create_directories(rt);
    fs::create_directories(home);
    write_executable_script(dummy_app_bin, "#!/bin/sh\nexit 0\n");

    write_executable_script(
        installer,
        "#!/bin/sh\n"
        "set -eu\n"
        "{\n"
        "  printf 'ARG=%s\\n' \"$1\"\n"
        "  printf 'HOME=%s\\n' \"${HOME:-}\"\n"
        "  printf 'DATA_DIR=%s\\n' \"${CALIPER_DATA_DIR:-}\"\n"
        "  printf 'UV_PYTHON_INSTALL_DIR=%s\\n' \"${UV_PYTHON_INSTALL_DIR:-}\"\n"
        "} > '" + install_log.string() + "'\n"
        "if [ -f '" + fail_flag.string() + "' ]; then\n"
        "  printf 'mock installer failed: offline\\n' >&2\n"
        "  exit 1\n"
        "fi\n"
        "if [ \"$1\" = '--cli-only' ]; then\n"
        "  mkdir -p \"$HOME/.local/bin\"\n"
        "  ln -sfn '" + dummy_app_bin.string() + "' \"$HOME/.local/bin/caliper\"\n"
        "  printf 'export PATH=\"$HOME/.local/bin:$PATH\"\\n' >> \"$HOME/.zprofile\"\n"
        "  exit 0\n"
        "fi\n"
        "if [ \"$1\" = '--runtime-only' ]; then\n"
        "  mkdir -p \"$CALIPER_DATA_DIR/venv/bin\" \"$CALIPER_DATA_DIR/bin\"\n"
        "  cat <<'PYEOF' > \"$CALIPER_DATA_DIR/venv/bin/python\"\n"
        "#!/bin/sh\n"
        "if [ -f '" + examples_flag.string() + "' ]; then\n"
        "  printf '{\"caliper\":true,\"caliper.agent\":true,\"torch\":true,\"torchvision\":true,\"caliper.finish\":true,"
        "\"transformers\":false,\"transformer_lens\":false,\"sae_lens\":false,\"nnsight\":false,"
        "\"circuit_tracer\":false,\"anywidget\":false}\\n'\n"
        "else\n"
        "  printf '{\"caliper\":true,\"caliper.agent\":true,\"torch\":false,\"torchvision\":false,\"caliper.finish\":false,"
        "\"transformers\":false,\"transformer_lens\":false,\"sae_lens\":false,\"nnsight\":false,"
        "\"circuit_tracer\":false,\"anywidget\":false}\\n'\n"
        "fi\n"
        "PYEOF\n"
        "  chmod +x \"$CALIPER_DATA_DIR/venv/bin/python\"\n"
        "  cat <<'UVEOF' > \"$CALIPER_DATA_DIR/bin/uv\"\n"
        "#!/bin/sh\n"
        "case \"$*\" in\n"
        "  *torchvision*|*examples*) : > '" + examples_flag.string() + "' ;;\n"
        "esac\n"
        "exit 0\n"
        "UVEOF\n"
        "  chmod +x \"$CALIPER_DATA_DIR/bin/uv\"\n"
        "  exit 0\n"
        "fi\n"
        "exit 1\n");

    agent::MemoryKeyStore keys;
    std::vector<std::tuple<std::string, std::string, std::string>> logs;
    auto make_opts = [&] {
        AgentSettings::Options o = options_in(dir, &keys);
        o.setup_runtime_dir = rt.string();
        o.installer_script = installer.string();
        o.setup_home_dir = home.string();
        o.first_launch_path = first_launch_file.string();
        o.log = [&](const std::string& e, const std::string& obj, const std::string& det) {
            logs.emplace_back(e, obj, det);
        };
        return o;
    };

    const WidgetMeasure measure = [](const std::string& t, WidgetFont) { return 8.0f * (float)t.size(); };

    // 1. Fresh start offers First-Launch Setup with plain-text change summaries and valid layout.
    {
        AgentSettings s;
        s.start(make_opts());
        REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
        s.frame();

        CHECK(s.has_setup_controls());
        CHECK_FALSE(s.has_python_features());
        CHECK(s.has_first_launch_offer());

        const std::string expected_cli_sum = cli_setup_change_summary(s.setup_state());
        const std::string expected_py_sum = runtime_setup_change_summary(s.setup_state());
        const auto fl_text = s.first_launch_visible_text();
        CHECK(contains(fl_text, "First-Launch Setup"));
        CHECK(contains(fl_text, "Later"));
        CHECK_FALSE(contains(fl_text, "esc Later"));
        CHECK(contains(fl_text, "caliper Command"));
        CHECK(contains(fl_text, "Private Python Environment"));
        CHECK(contains(fl_text, expected_cli_sum));
        CHECK(contains(fl_text, expected_py_sum));
        CHECK(contains(fl_text, "Install"));
        CHECK(contains(fl_text, "Set Up"));
        CHECK(contains(fl_text, "Skip"));

        // Settings also offers both setup rows before Python exists.
        const auto st_text = s.visible_text();
        CHECK(contains(st_text, "Close"));
        CHECK_FALSE(contains(st_text, "esc Close"));
        CHECK(contains(st_text, "Command Line & Python"));
        CHECK(contains(st_text, "caliper Command"));
        CHECK(contains(st_text, "Python Environment"));
        CHECK(contains(st_text, expected_cli_sum));
        CHECK(contains(st_text, expected_py_sum));
        CHECK(contains(st_text, "Install"));
        CHECK(contains(st_text, "Set Up"));

        for (const auto& size : std::vector<std::pair<float, float>>{{1280, 800}, {800, 600}}) {
            const WidgetRect area{0, 0, size.first, size.second};
            const FirstLaunchLayout fl =
                layout_first_launch_setup(s.first_launch_layout_input(area), AgentSettingsMetrics::for_text_scale(1.0f),
                                          measure);
            CHECK(area.contains(fl.window));
            const WidgetRect fl_box{fl.window.x, fl.window.y, fl.window.w, std::max(fl.window.h, fl.content_h)};
            const std::vector<WidgetRect> rects = {fl.title, fl.close, fl.subtitle, fl.cli_title, fl.cli_summary,
                                                   fl.cli_action, fl.cli_skip, fl.python_title, fl.python_summary,
                                                   fl.python_action, fl.python_skip};
            for (const auto& r : rects) {
                CHECK(r.w > 0.0f);
                CHECK(r.h > 0.0f);
                CHECK(fl_box.contains(r));
            }
            for (size_t i = 0; i < rects.size(); ++i)
                for (size_t j = i + 1; j < rects.size(); ++j) CHECK_FALSE(rects[i].overlaps(rects[j]));

            const AgentSettingsLayout sl =
                layout_agent_settings(s.layout_input(area), AgentSettingsMetrics::for_text_scale(1.0f), measure);
            CHECK(area.contains(sl.window));
            REQUIRE(sl.feature_labels.size() == 2);
            REQUIRE(sl.feature_buttons.size() == 2);
            for (size_t i = 0; i < 2; ++i) {
                CHECK_FALSE(sl.feature_labels[i].overlaps(sl.feature_buttons[i]));
            }
            CHECK_FALSE(sl.feature_labels[0].overlaps(sl.feature_labels[1]));
        }

        // 2. Skip CLI persists in first-launch.json and remains available in Settings.
        const int rev_before = s.revision();
        s.skip_cli_setup();
        CHECK(s.revision() == rev_before + 1);
        CHECK(s.cli_skipped());
        CHECK_FALSE(s.python_skipped());
        CHECK(s.has_first_launch_offer());
        CHECK(contains(s.first_launch_visible_text(), "Skipped"));
        CHECK(contains(s.visible_text(), "caliper Command"));
        CHECK(contains(s.visible_text(), "Install"));

        const json saved = json::parse(read_text(first_launch_file.string()));
        CHECK(saved.at("cli_skipped").get<bool>());
        CHECK_FALSE(saved.at("python_skipped").get<bool>());
    }

    // 3. Reload preserves cli_skipped; skipping Python too hides First-Launch Setup while Settings keeps both steps.
    {
        AgentSettings s;
        s.start(make_opts());
        REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
        s.frame();
        CHECK(s.cli_skipped());
        CHECK_FALSE(s.python_skipped());
        CHECK(s.has_first_launch_offer());

        s.skip_python_setup();
        CHECK(s.python_skipped());
        CHECK_FALSE(s.has_first_launch_offer());
        CHECK(s.first_launch_visible_text().empty());
        CHECK(s.has_setup_controls());
        CHECK(contains(s.visible_text(), "caliper Command"));
        CHECK(contains(s.visible_text(), "Install"));
        CHECK(contains(s.visible_text(), "Python Environment"));
        CHECK(contains(s.visible_text(), "Set Up"));
    }

    // Relaunch with both skipped stays quiet on first launch.
    {
        AgentSettings s;
        s.start(make_opts());
        REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
        s.frame();
        CHECK_FALSE(s.has_first_launch_offer());
        CHECK(s.has_setup_controls());
    }

    // 4. Full install flow: CLI failure surfaces note, then CLI + Python succeed, unlock features, and install examples.
    fs::remove(first_launch_file);
    {
        AgentSettings s;
        s.start(make_opts());
        REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
        s.frame();
        REQUIRE(s.has_first_launch_offer());

        // Failure path records stderr note and logs it.
        std::ofstream(fail_flag) << "1";
        REQUIRE(s.install_cli());
        CHECK(s.installing_step() == "cli");
        CHECK(contains(s.first_launch_visible_text(), "Installing..."));
        CHECK_FALSE(s.install_runtime());   // busy while CLI installs
        REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
        s.frame();
        CHECK(s.installing_step().empty());
        CHECK_FALSE(s.setup_state().has_cli);
        CHECK(s.feature_note().find("mock installer failed: offline") != std::string::npos);
        CHECK(contains(s.first_launch_visible_text(), s.feature_note()));
        REQUIRE_FALSE(logs.empty());
        CHECK(logs.back() == std::make_tuple(std::string("setup"), std::string("caliper command"), s.feature_note()));
        fs::remove(fail_flag);

        // CLI install succeeds.
        REQUIRE(s.install_cli());
        REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
        s.frame();
        CHECK(s.feature_note().empty());
        CHECK(s.setup_state().has_cli);
        CHECK(s.has_first_launch_offer());
        CHECK(logs.back() == std::make_tuple(std::string("setup"), std::string("caliper command"),
                                             std::string("installed")));
        const std::string cli_inv = read_text(install_log.string());
        CHECK(cli_inv.find("ARG=--cli-only") != std::string::npos);
        CHECK(cli_inv.find("HOME=" + home.string()) != std::string::npos);
        CHECK(cli_inv.find("DATA_DIR=" + rt.string()) != std::string::npos);

        // Python runtime install succeeds, updates options().python, and unlocks Python Features on First-Launch card.
        REQUIRE(s.install_runtime());
        CHECK(s.installing_step() == "python");
        CHECK(contains(s.first_launch_visible_text(), "Setting up..."));
        REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
        s.frame();
        CHECK(s.installing_step().empty());
        CHECK(s.feature_note().empty());
        CHECK(s.setup_state().has_python);
        CHECK(s.has_python_features());
        CHECK(s.options().python == (rt / "venv" / "bin" / "python").string());
        CHECK(s.has_first_launch_offer());
        CHECK(logs.back() == std::make_tuple(std::string("setup"), std::string("Python environment"),
                                             std::string("installed")));
        const std::string py_inv = read_text(install_log.string());
        CHECK(py_inv.find("ARG=--runtime-only") != std::string::npos);
        CHECK(py_inv.find("HOME=" + home.string()) != std::string::npos);
        CHECK(py_inv.find("DATA_DIR=" + rt.string()) != std::string::npos);
        CHECK(py_inv.find("UV_PYTHON_INSTALL_DIR=" + (rt / "python").string()) != std::string::npos);

        const auto unlocked = s.first_launch_visible_text();
        CHECK(contains(unlocked, "Done"));
        CHECK(contains(unlocked, "Python Features"));
        CHECK(contains(unlocked, "PyTorch"));
        CHECK(contains(unlocked, "Examples"));
        CHECK(contains(unlocked, "Interpretability"));
        CHECK(contains(unlocked, "Notebook Widgets"));

        // Verify layout with unlocked features has zero overlaps.
        for (const auto& size : std::vector<std::pair<float, float>>{{1280, 800}, {800, 600}}) {
            const WidgetRect area{0, 0, size.first, size.second};
            const FirstLaunchLayout fl =
                layout_first_launch_setup(s.first_launch_layout_input(area), AgentSettingsMetrics::for_text_scale(1.0f),
                                          measure);
            CHECK(area.contains(fl.window));
            REQUIRE(fl.feature_labels.size() == 4);
            REQUIRE(fl.feature_buttons.size() == 4);
            const WidgetRect fl_box{fl.window.x, fl.window.y, fl.window.w, std::max(fl.window.h, fl.content_h)};
            std::vector<WidgetRect> rects = {fl.title, fl.close, fl.subtitle, fl.cli_title, fl.cli_summary,
                                             fl.cli_action, fl.python_title, fl.python_summary, fl.python_action,
                                             fl.features_title};
            for (size_t i = 0; i < 4; ++i) {
                rects.push_back(fl.feature_labels[i]);
                rects.push_back(fl.feature_buttons[i]);
            }
            for (const auto& r : rects) CHECK(fl_box.contains(r));
            for (size_t i = 0; i < rects.size(); ++i)
                for (size_t j = i + 1; j < rects.size(); ++j) CHECK_FALSE(rects[i].overlaps(rects[j]));
        }

        // Install an optional feature from the unlocked session.
        REQUIRE(s.install_feature("examples"));
        REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
        s.frame();
        CHECK(s.feature_note().empty());
        bool examples_installed = false;
        for (const auto& f : s.python_features()) {
            if (f.id == "examples") examples_installed = f.installed;
        }
        CHECK(examples_installed);

        // Dismiss closes the card for this session.
        s.dismiss_first_launch();
        CHECK_FALSE(s.has_first_launch_offer());
        CHECK(s.first_launch_visible_text().empty());
    }

    // 5. Relaunch after CLI + Python are installed no longer offers First-Launch Setup.
    {
        AgentSettings s;
        s.start(make_opts());
        REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
        s.frame();
        CHECK_FALSE(s.has_first_launch_offer());
        CHECK(s.has_setup_controls());
        CHECK(s.has_python_features());
        CHECK(s.setup_state().has_cli);
        CHECK(s.setup_state().has_python);
        // Setup rows (caliper Command, Python Environment) must NOT carry a Remove button,
        // while installed Python Features (PyTorch, Examples) DO carry a Remove button.
        const AgentSettingsLayoutInput in = s.layout_input({0, 0, 1280, 900});
        REQUIRE(in.feature_titles.size() == 6);
        REQUIRE(in.feature_secondary_actions.size() == 6);
        CHECK(in.feature_secondary_actions[0].empty());   // caliper Command
        CHECK(in.feature_secondary_actions[1].empty());   // Python Environment
        CHECK(in.feature_secondary_actions[2] == "Remove");   // PyTorch
        CHECK(in.feature_secondary_actions[3] == "Remove");   // Examples
        CHECK(in.feature_secondary_actions[4].empty());   // Interpretability
        CHECK(in.feature_secondary_actions[5].empty());   // Notebook Widgets
    }
}

TEST_CASE("agent settings: Python Features Remove layout, Removing... state, uv pip uninstall, and re-probe") {
    const std::string dir = tmp_dir("python-features-remove");
    const fs::path rt = fs::path(dir) / "rt";
    const fs::path py = rt / "venv" / "bin" / "python";
    const fs::path uv = rt / "bin" / "uv";
    const fs::path torch_flag = rt / "torch.installed";
    const fs::path tv_flag = rt / "torchvision.installed";
    const fs::path fail_flag = rt / "remove.fail";
    const fs::path gate_flag = rt / "remove.gate";
    const fs::path uv_log = rt / "uv-remove.log";

    fs::create_directories(rt);
    std::ofstream(torch_flag) << "1";
    std::ofstream(tv_flag) << "1";

    write_executable_script(
        py,
        "#!/bin/sh\n"
        "t=false; tv=false\n"
        "[ -f '" + torch_flag.string() + "' ] && t=true\n"
        "[ -f '" + tv_flag.string() + "' ] && tv=true\n"
        "printf '{\"caliper\":true,\"caliper.agent\":true,\"torch\":%s,\"torchvision\":%s,\"caliper.finish\":%s,"
        "\"transformers\":false,\"transformer_lens\":false,\"sae_lens\":false,\"nnsight\":false,"
        "\"circuit_tracer\":false,\"anywidget\":false}\\n' \"$t\" \"$tv\" \"$tv\"\n");

    write_executable_script(
        uv,
        "#!/bin/sh\n"
        "printf 'ARGS:%s\\n' \"$*\" > '" + uv_log.string() + "'\n"
        "if [ -f '" + gate_flag.string() + "' ]; then\n"
        "  i=0\n"
        "  while [ -f '" + gate_flag.string() + "' ] && [ $i -lt 500 ]; do\n"
        "    sleep 0.02\n"
        "    i=$((i + 1))\n"
        "  done\n"
        "fi\n"
        "if [ -f '" + fail_flag.string() + "' ]; then\n"
        "  printf 'permission denied removing package\\n' >&2\n"
        "  exit 1\n"
        "fi\n"
        "for a in \"$@\"; do\n"
        "  [ \"$a\" = 'torchvision' ] && rm -f '" + tv_flag.string() + "'\n"
        "  [ \"$a\" = 'torch' ] && rm -f '" + torch_flag.string() + "' '" + tv_flag.string() + "'\n"
        "done\n"
        "exit 0\n");

    agent::MemoryKeyStore keys;
    std::vector<std::tuple<std::string, std::string, std::string>> logs;
    AgentSettings s;
    AgentSettings::Options o = options_in(dir, &keys);
    o.setup_runtime_dir = rt.string();
    o.log = [&](const std::string& e, const std::string& obj, const std::string& det) {
        logs.emplace_back(e, obj, det);
    };
    s.start(o);
    REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
    s.frame();

    REQUIRE(s.has_python_features());
    REQUIRE(s.python_features().size() == 4);
    CHECK(s.python_features()[0].installed);   // torch
    CHECK(s.python_features()[1].installed);   // examples
    CHECK_FALSE(s.python_features()[2].installed);
    CHECK_FALSE(s.python_features()[3].installed);
    CHECK(contains(s.visible_text(), "Installed"));
    CHECK(contains(s.visible_text(), "Remove"));

    // Verify Remove button layout at two sizes: non-empty for installed features, empty for others, zero overlaps.
    const WidgetMeasure measure = [](const std::string& t, WidgetFont) { return 8.0f * (float)t.size(); };
    for (const auto& size : std::vector<std::pair<float, float>>{{1280, 900}, {800, 640}}) {
        const WidgetRect area{0, 0, size.first, size.second};
        const AgentSettingsLayoutInput in = s.layout_input(area);
        REQUIRE(in.feature_secondary_actions.size() == 4);
        CHECK(in.feature_secondary_actions[0] == "Remove");
        CHECK(in.feature_secondary_actions[1] == "Remove");
        CHECK(in.feature_secondary_actions[2].empty());
        CHECK(in.feature_secondary_actions[3].empty());
        const AgentSettingsLayout L = layout_agent_settings(in, AgentSettingsMetrics::for_text_scale(1.0f), measure);
        REQUIRE(L.feature_secondary_buttons.size() == 4);
        CHECK_FALSE(L.feature_secondary_buttons[0].empty());
        CHECK_FALSE(L.feature_secondary_buttons[1].empty());
        CHECK(L.feature_secondary_buttons[2].empty());
        CHECK(L.feature_secondary_buttons[3].empty());
        const WidgetRect box{L.window.x, L.window.y, L.window.w, std::max(L.window.h, L.content_h)};
        std::vector<WidgetRect> rects = {L.features_title};
        for (size_t i = 0; i < 4; ++i) {
            rects.push_back(L.feature_labels[i]);
            rects.push_back(L.feature_buttons[i]);
            if (!L.feature_secondary_buttons[i].empty()) rects.push_back(L.feature_secondary_buttons[i]);
        }
        for (const auto& r : rects) CHECK(box.contains(r));
        for (size_t i = 0; i < rects.size(); ++i)
            for (size_t j = i + 1; j < rects.size(); ++j) CHECK_FALSE(rects[i].overlaps(rects[j]));
    }

    // Cannot remove an uninstalled feature.
    CHECK_FALSE(s.remove_feature("notebook"));

    // Start removing examples while gated: shows Removing... and blocks concurrent feature/demo actions.
    std::ofstream(gate_flag) << "1";
    const int rev_before = s.revision();
    REQUIRE(s.remove_feature("examples"));
    CHECK(s.removing_feature() == "examples");
    CHECK(contains(s.visible_text(), "Removing..."));
    CHECK_FALSE(s.install_feature("notebook"));
    CHECK_FALSE(s.remove_feature("torch"));
    CHECK_FALSE(s.request_install_demo("circuit-trace"));
    fs::remove(gate_flag);

    REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
    s.frame();

    CHECK(s.revision() == rev_before + 1);
    CHECK(s.removing_feature().empty());
    CHECK(s.feature_note().empty());
    CHECK(s.python_features()[0].installed);         // torch preserved
    CHECK_FALSE(s.python_features()[1].installed);   // examples removed
    const std::string invoked = read_text(uv_log.string());
    CHECK(invoked.find("pip uninstall --python " + py.string() + " torchvision") != std::string::npos);
    CHECK(invoked.find(" torch\n") == std::string::npos);
    REQUIRE_FALSE(logs.empty());
    CHECK(logs.back() == std::make_tuple(std::string("python feature"), std::string("Examples"),
                                         std::string("removed")));

    // Removal failure surfaces stderr error in feature_note_ and keeps torch installed.
    std::ofstream(fail_flag) << "1";
    REQUIRE(s.remove_feature("torch"));
    REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
    s.frame();
    CHECK(s.feature_note().find("permission denied removing package") != std::string::npos);
    CHECK(s.python_features()[0].installed);
    fs::remove(fail_flag);

    // Removal of torch succeeds and clears feature_note_.
    REQUIRE(s.remove_feature("torch"));
    REQUIRE(wait_until([&] { return !s.features_busy(); }, std::chrono::seconds(15)));
    s.frame();
    CHECK(s.feature_note().empty());
    CHECK_FALSE(s.python_features()[0].installed);
    CHECK(s.layout_input({0, 0, 1280, 900}).feature_secondary_actions[0].empty());
}

TEST_SUITE_END();
