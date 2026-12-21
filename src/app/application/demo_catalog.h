// Resolve demo entries and their setup requirements for the start screen.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

#if CALIPER_WITH_BUILDER
    void refresh_external_demos() {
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

    const caliper_host::BuiltInDemo* find_builtin_demo(const std::string& id) const {
        if (active_demo_ && active_demo_->id == id) return &*active_demo_;
        for (const auto& d : external_demos_) if (d.id == id) return &d;
        for (const caliper_host::BuiltInDemo& d : builtin_demos_) {
            if (d.id == id) return &d;
        }
        return nullptr;
    }

    bool python_uses_managed(const std::string& python_exe) const {
        const auto& st = agent_settings_.setup_state();
        return agent_settings_.has_python_features() && !st.python_exe.empty() &&
               paths_refer_same(python_exe, st.python_exe);
    }

    void refresh_demo_python_state() {
        demo_agent_revision_ = agent_settings_.revision();
        demo_active_pythons_.clear();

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
            demo_active_pythons_[d.id] = py;
            if (!python_uses_managed(py) && !py.empty()) {
                needed_external.insert(py);
            }
        }

        // Cancel any in-flight probes for interpreters that are no longer active
        // (for example, after switching a demo onto the managed Python runtime).
        for (auto& [py, probe] : demo_feature_probes_) {
            if (needed_external.find(py) == needed_external.end()) {
                probe.cancel_inflight();
            }
        }

        for (const std::string& py : needed_external) {
            DemoFeatureProbe& probe = demo_feature_probes_[py];
            if ((!probe.probed && !probe.busy()) || probe.probed_python != py) {
                probe.start(py);
            }
        }
    }

    std::vector<LandingScreen::DemoEntry> build_landing_demos() const {
        std::vector<LandingScreen::DemoEntry> out;
        out.reserve(builtin_demos_.size());
        const char* run_py_env = std::getenv(caliper_env::kRunPython);
        const bool env_override = run_py_env && *run_py_env;
        const std::string& installing = agent_settings_.installing_feature();
        const auto& st = agent_settings_.setup_state();

        for (const caliper_host::BuiltInDemo& d : builtin_demos_) {
            LandingScreen::DemoEntry item;
            item.demo = d;
            const auto py_it = demo_active_pythons_.find(d.id);
            const std::string active_py = py_it != demo_active_pythons_.end() ? py_it->second : std::string();
            const bool uses_managed = python_uses_managed(active_py);
            const auto probe_it = (!uses_managed && !active_py.empty())
                                      ? demo_feature_probes_.find(active_py)
                                      : demo_feature_probes_.end();
            const DemoFeatureProbe* probe = probe_it != demo_feature_probes_.end() ? &probe_it->second : nullptr;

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

    void request_install_feature(const std::string& feature_id) {
        if (agent_settings_.install_feature(feature_id)) {
            landing_.log("setup", feature_id, "installing Python feature");
        } else {
            const std::string detail = agent_settings_.feature_note().empty()
                                           ? ("Run: caliper setup " + feature_id)
                                           : agent_settings_.feature_note();
            landing_.log("setup", feature_id, detail);
        }
    }

    std::string demo_for_instrument(const caliper_host::InstrumentEntry& entry) const {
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
