// The frame thread selects and starts demos. Each Python probe owns its
// workers and leaves the feature unavailable if the check fails.
#include "app/application/application.h"
#include <string>
#if CALIPER_WITH_BUILDER
#include "app/application/demo_feature_probe.h"
#include "app/builder/demo_files.h"
#include "app/builder/demo_open.h"
#include "app/pages/landing_screen.h"
#include "app/pages/workspace_restore.h"
#include "app/shell/demo_workspace.h"
#include "app/shell/stream_attach.h"
#include "cli/cli_demo.h"
#include "cli/cli_setup.h"
#include "core/blueprint/blueprint.h"
#include "core/error.h"
#include "core/platform/subprocess.h"
#include "core/runner/model_runner.h"
#include "protocol/base/app_paths.h"
#include "protocol/env_gen.h"
#include "runtime/instrument_host/instrument_loader.h"
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <set>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>
#endif
#if defined(__APPLE__) && CALIPER_WITH_BUILDER
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_net_source.h"
#include "runtime/live/live_views_state.h"
#endif

namespace caliper_app {

#if CALIPER_WITH_BUILDER
static bool paths_refer_same(const std::string& a, const std::string& b) {
    if (a.empty() || b.empty()) return false;
    if (a == b) return true;
    std::error_code ec;
    const auto pa = std::filesystem::weakly_canonical(std::filesystem::path(a), ec);
    if (ec) return false;
    const auto pb = std::filesystem::weakly_canonical(std::filesystem::path(b), ec);
    if (ec) return false;
    return pa == pb;
}

DemoFeatureProbe::~DemoFeatureProbe() { shutdown(); }

void DemoFeatureProbe::reap_retired() {
    for (auto it = retired.begin(); it != retired.end();) {
        if (!it->thread.joinable()) {
            it = retired.erase(it);
        } else if (!it->shared || it->shared->done.load(std::memory_order_acquire)) {
            it->thread.join();
            it = retired.erase(it);
        } else {
            ++it;
        }
    }
}

void DemoFeatureProbe::cancel_inflight() {
    if (active.shared) {
        active.shared->cancel.store(true, std::memory_order_release);
        if (active.thread.joinable()) {
            if (active.shared->done.load(std::memory_order_acquire)) {
                active.thread.join();
            } else {
                retired.push_back(std::move(active));
            }
        }
        active = Worker{};
    }
    reap_retired();
}

void DemoFeatureProbe::shutdown() {
    if (active.shared) active.shared->cancel.store(true, std::memory_order_release);
    if (active.thread.joinable()) active.thread.join();
    active = Worker{};
    for (Worker& w : retired) {
        if (w.shared) w.shared->cancel.store(true, std::memory_order_release);
        if (w.thread.joinable()) w.thread.join();
    }
    retired.clear();
}

void DemoFeatureProbe::start(const std::string& python_exe) {
    cancel_inflight();
    probed = false;
    probed_python = python_exe;
    installed.clear();
    if (python_exe.empty()) {
        probed = true;
        return;
    }
    auto shared = std::make_shared<Shared>();

    const std::vector<caliper_host::SetupFeatureSpec> features = caliper_host::setup_features();
    std::vector<std::string> modules;
    std::set<std::string> seen;
    for (const caliper_host::SetupFeatureSpec& f : features) {
        for (const std::string& m : f.probe_modules) {
            if (seen.insert(m).second) modules.push_back(m);
        }
    }

    active.shared = shared;
    active.thread = std::thread([shared, python_exe, features, modules = std::move(modules)] {
        static const char kProbeCode[] =
            "import importlib.util, json, sys\n"
            "def _has(m):\n"
            "    try:\n"
            "        if importlib.util.find_spec(m) is not None: return True\n"
            "    except Exception:\n"
            "        pass\n"
            "    try:\n"
            "        parent, attr = m.rsplit('.', 1)\n"
            "        return hasattr(importlib.import_module(parent), attr)\n"
            "    except Exception:\n"
            "        return False\n"
            "print(json.dumps({m: _has(m) for m in sys.argv[1:]}))\n";

        std::string out;
        if (!shared->cancel.load(std::memory_order_acquire)) {
            caliper_builder::acp::SpawnOptions spawn;
            spawn.argv.reserve(3 + modules.size());
            spawn.argv.push_back(python_exe);
            spawn.argv.push_back("-c");
            spawn.argv.push_back(kProbeCode);
            for (const std::string& m : modules) spawn.argv.push_back(m);
            spawn.inherit_environment = true;
            spawn.new_process_group = true;

            caliper_builder::Error err;
            auto proc = caliper_builder::acp::Process::spawn(spawn, &err);
            if (proc) {
                proc->close_stdin();
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
                bool cancelled = false;
                bool timed_out = false;
                char buf[4096];
                while (true) {
                    if (shared->cancel.load(std::memory_order_acquire)) {
                        cancelled = true;
                        break;
                    }
                    if (std::chrono::steady_clock::now() >= deadline) {
                        timed_out = true;
                        break;
                    }
                    std::size_t got = 0;
                    const auto io = proc->read_stdout(buf, sizeof(buf), &got, 50);
                    if (io == caliper_builder::acp::IoStatus::ok && got > 0) {
                        if (out.size() + got <= 256u * 1024u) out.append(buf, got);
                    } else if (io == caliper_builder::acp::IoStatus::eof ||
                               io == caliper_builder::acp::IoStatus::error) {
                        break;
                    }
                }
                caliper_builder::acp::ExitStatus st;
                if (cancelled) {
                    proc->terminate(0);
                } else if (timed_out) {
                    proc->terminate(1000);
                } else {
                    const auto wait_end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                    while (!proc->wait_for(25, &st)) {
                        if (shared->cancel.load(std::memory_order_acquire)) {
                            proc->terminate(0);
                            break;
                        }
                        if (std::chrono::steady_clock::now() >= wait_end) {
                            proc->terminate(1000);
                            break;
                        }
                    }
                }
            }
        }

        std::map<std::string, bool> result;
        if (!shared->cancel.load(std::memory_order_acquire) && !out.empty()) {
            const auto pos = out.rfind('{');
            const std::string slice = pos == std::string::npos ? out : out.substr(pos);
            const nlohmann::json parsed = nlohmann::json::parse(slice, nullptr, false);
            if (parsed.is_object()) {
                for (const caliper_host::SetupFeatureSpec& f : features) {
                    bool ok = !f.probe_modules.empty();
                    for (const std::string& m : f.probe_modules) {
                        const auto it = parsed.find(m);
                        if (it == parsed.end() || !it->is_boolean() || !it->get<bool>()) {
                            ok = false;
                            break;
                        }
                    }
                    result[f.id] = ok;
                }
            }
        }
        {
            std::lock_guard<std::mutex> lock(shared->m);
            if (!shared->cancel.load(std::memory_order_acquire)) shared->installed = std::move(result);
        }
        shared->done.store(true, std::memory_order_release);
    });
}

bool DemoFeatureProbe::busy() const {
    return active.shared != nullptr;
}

void DemoFeatureProbe::frame() {
    reap_retired();
    if (!active.shared || !active.shared->done.load(std::memory_order_acquire)) return;
    std::map<std::string, bool> found;
    {
        std::lock_guard<std::mutex> lock(active.shared->m);
        found = std::move(active.shared->installed);
    }
    if (active.thread.joinable()) active.thread.join();
    active = Worker{};
    installed = std::move(found);
    probed = true;
}
#endif

#if CALIPER_WITH_BUILDER
void CaliperApp::refresh_external_demos() {
    std::vector<caliper_host::DemoSpec> catalog;
    if (!caliper_host::load_demo_catalog(&catalog)) return;
    external_demos_ = caliper_host::discover_external_demos(caliper::demo_workspaces_root(), catalog);
    const std::string managed = (std::filesystem::path(caliper::managed_runtime_dir()) / "demos").string();
    if (managed != caliper::demo_workspaces_root()) {
        for (auto& demo : caliper_host::discover_external_demos(managed, catalog))
            if (demo.status != "Not installed")
                for (auto& entry : external_demos_) if (entry.id == demo.id) entry = std::move(demo);
    }
}

const caliper_host::BuiltInDemo* CaliperApp::find_builtin_demo(const std::string& id) const {
    if (active_demo_ && active_demo_->id == id) return &*active_demo_;
    for (const auto& d : external_demos_) if (d.id == id) return &d;
    for (const caliper_host::BuiltInDemo& d : builtin_demos_) {
        if (d.id == id) return &d;
    }
    return nullptr;
}

bool CaliperApp::python_uses_managed(const std::string& python_exe) const {
    const auto& st = agent_settings_.setup_state();
    return agent_settings_.has_python_features() && !st.python_exe.empty() &&
           paths_refer_same(python_exe, st.python_exe);
}

void CaliperApp::refresh_demo_python_state() {
    demo_python_.revision = agent_settings_.revision();
    demo_python_.interpreters.clear();

    const std::filesystem::path demos_root(caliper::demo_workspaces_root());
    const auto& st = agent_settings_.setup_state();
    std::set<std::string> needed_external;

    for (const caliper_host::BuiltInDemo& d : builtin_demos_) {
        caliper_runner::ModelRunner::Options ro;
        ro.workspace = (demos_root / d.id / "workspace").lexically_normal().string();
        std::string py_err;
        std::string py = caliper_runner::runner_python(ro, &py_err);
        if (py.empty() && st.has_python) {
            py = st.python_exe;
        }
        demo_python_.interpreters[d.id] = py;
        if (!python_uses_managed(py) && !py.empty()) {
            needed_external.insert(py);
        }
    }

    // Cancel any in-flight probes for interpreters that are no longer active
    // (for example, after switching a demo onto the managed Python runtime).
    for (auto& [py, probe] : demo_python_.probes) {
        if (needed_external.find(py) == needed_external.end()) {
            probe.cancel_inflight();
        }
    }

    for (const std::string& py : needed_external) {
        DemoFeatureProbe& probe = demo_python_.probes[py];
        if ((!probe.probed && !probe.busy()) || probe.probed_python != py) {
            probe.start(py);
        }
    }
}

std::vector<LandingScreen::DemoEntry> CaliperApp::build_landing_demos() const {
    std::vector<LandingScreen::DemoEntry> out;
    out.reserve(builtin_demos_.size());
    const char* run_py_env = std::getenv(caliper_env::kRunPython);
    const bool env_override = run_py_env && *run_py_env;
    const std::string& installing = agent_settings_.installing_feature();
    const auto& st = agent_settings_.setup_state();

    for (const caliper_host::BuiltInDemo& d : builtin_demos_) {
        LandingScreen::DemoEntry item;
        item.demo = d;
        const auto py_it = demo_python_.interpreters.find(d.id);
        const std::string active_py = py_it != demo_python_.interpreters.end() ? py_it->second : std::string();
        const bool uses_managed = python_uses_managed(active_py);
        const auto probe_it = (!uses_managed && !active_py.empty())
                                  ? demo_python_.probes.find(active_py)
                                  : demo_python_.probes.end();
        const DemoFeatureProbe* probe = probe_it != demo_python_.probes.end() ? &probe_it->second : nullptr;

        if (!d.python_features.empty()) {
            for (const std::string& feat : d.python_features) {
                if (!installing.empty() && installing == feat) {
                    item.installing_feature = feat;
                    break;
                }
            }
            const bool managed_probing =
                (uses_managed || (!env_override && !st.has_python)) &&
                agent_settings_.features_busy() && installing.empty();
            const bool external_probing = !uses_managed && probe != nullptr && probe->busy();
            if (item.installing_feature.empty() && (managed_probing || external_probing)) {
                item.checking = true;
            } else if (item.installing_feature.empty()) {
                for (const std::string& feat : d.python_features) {
                    bool installed = false;
                    if (uses_managed) {
                        for (const caliper_host::SetupFeatureStatus& fs : agent_settings_.python_features()) {
                            if (fs.id == feat) {
                                installed = fs.installed;
                                break;
                            }
                        }
                    } else if (probe != nullptr) {
                        const auto it = probe->installed.find(feat);
                        installed = it != probe->installed.end() && it->second;
                    }
                    if (!installed) item.missing_features.push_back(feat);
                }
                if (!item.missing_features.empty()) {
                    if (uses_managed && !st.uv_exe.empty() &&
                        !caliper_host::build_feature_install_argv(st, {item.missing_features.front()}).empty()) {
                        item.can_install = true;
                    }
                    if (!agent_settings_.feature_note().empty()) {
                        item.install_note = agent_settings_.feature_note();
                    }
                }
            }
        }
        // A changed demo script is never started. The inspector says so, until a run attaches.
        if (item.install_note.empty())
            item.install_note = demo_script_check_.notice(
                d, (std::filesystem::path(caliper::demo_workspaces_root()) / d.id / "workspace").string(), live_.attached());
        out.push_back(std::move(item));
    }
    for (const auto& demo : external_demos_) {
        LandingScreen::DemoEntry item;
        item.demo = demo;
        if (agent_settings_.demos_busy() && agent_settings_.active_demo_id() == demo.id) {
            item.demo.status = "Installing";
            item.demo.launchable = false;
        }
        item.install_note = item.demo.launch_note;
        if (item.install_note.empty() && item.demo.launchable)
            item.install_note = demo_script_check_.notice(item.demo, {}, live_.attached());
        out.push_back(std::move(item));
    }
    return out;
}

void CaliperApp::request_install_feature(const std::string& feature_id) {
    if (agent_settings_.install_feature(feature_id)) {
        landing_.log("setup", feature_id, "installing Python feature");
    } else {
        const std::string detail = agent_settings_.feature_note().empty()
                                       ? ("Run: caliper setup " + feature_id)
                                       : agent_settings_.feature_note();
        landing_.log("setup", feature_id, detail);
    }
}

std::string CaliperApp::demo_for_instrument(const caliper_host::InstrumentEntry& entry) const {
    const auto folder = std::filesystem::path(entry.folder).lexically_normal();
    auto matches = [&](const auto& demo) {
        const auto installed = std::filesystem::path(demo.source_dir) / "instruments";
        const auto workspace = std::filesystem::path(caliper::demo_workspaces_root()) / demo.id / "workspace/instruments";
        return folder.parent_path() == installed || folder.parent_path() == workspace;
    };
    if (active_demo_ && matches(*active_demo_)) return active_demo_->id;
    for (const auto& demo : builtin_demos_) if (matches(demo)) return demo.id;
    for (const auto& demo : external_demos_) if (matches(demo)) return demo.id;
    return {};
}
#endif

#if CALIPER_WITH_BUILDER
void CaliperApp::request_launch_demo(const std::string& demo_id, const std::string& instrument, bool by_person,
                                     bool mnist_script) {
    const auto* demo = find_builtin_demo(demo_id);
    if (!demo) return;
    for (const auto& item : build_landing_demos()) {
        if (item.demo.id != demo_id) continue;
        if (!item.demo.launchable || !item.missing_features.empty()) {
            landing_.log("demo", demo->title, item.demo.launch_note.empty()
                ? LandingScreen::demo_missing_feature_message(demo->title, item.missing_features) : item.demo.launch_note);
            return;
        }
        if (item.checking || !item.installing_feature.empty() || item.demo.status == "Installing") return;
    }
    mnist_script = mnist_script && demo->id == "mnist" && demo->demo_dir.empty();
    caliper_host::request_demo_workspace(save_prompt_, workspace_dir_, *demo, [this, demo_id, instrument, by_person, mnist_script] {
        demo_without_run_ = false;
        demo_launch_by_person_ = by_person;
        pending_demo_launch_id_ = demo_id;
        pending_demo_instrument_ = instrument;
        pending_mnist_script_launch_ = mnist_script;
    });
}

#ifdef __APPLE__
bool CaliperApp::can_open_live_mnist() {
    const auto& st = live_.status();
    if (live_url_.empty() || !st.alive || st.pending || st.session.empty() ||
        !live_.attached() || !runner_) return false;
    const auto* demo = find_builtin_demo("mnist");
    if (!demo || !demo->demo_dir.empty()) return false;
    auto* core = live_.core();
    auto* net = dynamic_cast<caliper_live::NetSource*>(caliper_live_stream(core));
    return net && net->programs_ready(nullptr) && net->supports_interpretation() &&
           caliper_live_views::find(core, "probe.class_separation.images") &&
           caliper_live_views::find(core, "probe.class_separation.labels") &&
           caliper_live_views::find(core, "probe.class_separation.logits") &&
           runner_->run_for_stream(live_url_).empty();
}
#endif

void CaliperApp::launch_builtin_demo_now(const std::string& demo_id, const std::string& instrument,
                                         const std::string& stream, bool mnist_script) {
    const auto* found = find_builtin_demo(demo_id);
    if (!found) return;
    caliper_host::BuiltInDemo demo = *found;
    const bool local_run_requested = stream.empty() && demo_launch_by_person_ &&
        demo.demo_dir.empty() && !demo.run_script.empty();
    const auto target = std::filesystem::path(caliper::demo_workspaces_root()) / demo.id / "workspace";
    std::error_code ec;
    const bool same = active_demo_ && active_demo_->id == demo.id &&
                      std::filesystem::equivalent(workspace_dir_, target, ec) && !ec;
    if (!same) {
        std::string workspace, error;
        const auto preparation_failed = [&] {
            landing_.log("demo failed", demo.title, error);
            if (local_run_requested) demo_launch_without_child_ = error;
            if (mnist_script && blueprint_ui_) blueprint_ui_->mnist_launch_refused();
        };
        auto skipped = [&](const std::string& path) { landing_.log("demo update skipped", demo.title, path); };
        auto noted = [&](const std::string& event, const std::string& detail) {
            std::cerr << "[demo] " << event << ": " << detail << std::endl;
            landing_.log(event, demo.title, detail);
        };
        if (!caliper_host::materialize_demo_workspace(demo, caliper::demo_workspaces_root(), &workspace, &error,
                                                      skipped, noted)) {
            preparation_failed();
            return;
        }
        caliper_builder::blueprint::Blueprint capture;
        if (!caliper_host::prepare_demo_launch(demo, workspace, &capture, &error)) {
            preparation_failed();
            return;
        }
        after_workspace_close([this, demo = std::move(demo), capture = std::move(capture),
                               workspace, instrument, stream, mnist_script]() mutable {
            active_demo_ = std::move(demo);
            demo_capture_ = std::move(capture);
            demo_forks_attempted_.clear();
            demo_runs_cache_.clear();
            switch_workspace(workspace, "demo");
            program_host_.set_capture_blueprint(demo_capture_);
            if (!stream.empty()) {
                // The new workspace owns retention before the first subscription.
                pending_stream_ = caliper_host::StreamAttachRequest{stream, caliper_host::StreamAttachIntent::Demo};
            }
            open_demo_tab(instrument, stream, mnist_script);
        });
        return;
    }
    session_->open_for_action();
    open_demo_tab(instrument, stream, mnist_script);
}

void CaliperApp::open_demo_tab(const std::string& instrument, const std::string& stream, bool mnist_script) {
    if (!stream.empty()) {
        stream_demo_ = true;
        demo_launch_by_person_ = false;
    }
    caliper_host::remember_demo_workspace(active_demo_->id);
    // An instrument that this update deleted is gone from the workspace: the demo opens its default instrument.
    std::error_code ec;
    const bool requested_present = instrument.empty() ||
        std::filesystem::is_directory(std::filesystem::path(workspace_dir_) / "instruments" / instrument, ec);
    caliper_host::open_demo_document(save_prompt_, *active_demo_, requested_present ? instrument : std::string(),
        {pending_blueprint_open_, pending_blueprint_source_, pending_mnist_script_open_, demo_open_inflight_,
         pending_demo_run_, pending_mnist_script_run_, mnist_script},
        [this] { open_blueprint_page(); return blueprint_page_->instrument_id(); });
    landing_.log("demo", active_demo_->title, home_relative(workspace_dir_));
}
#else
void CaliperApp::launch_builtin_demo_now(const std::string&, const std::string&, const std::string&, bool) {}
#endif

} // namespace caliper_app
