// Check optional packages in the Python environment of a demo.
// The probe owns its workers. A failed check leaves the feature unavailable.
#pragma once

#if CALIPER_WITH_BUILDER
namespace {

bool paths_refer_same(const std::string& a, const std::string& b) {
    if (a.empty() || b.empty()) return false;
    if (a == b) return true;
    std::error_code ec;
    const auto pa = std::filesystem::weakly_canonical(std::filesystem::path(a), ec);
    if (ec) return false;
    const auto pb = std::filesystem::weakly_canonical(std::filesystem::path(b), ec);
    if (ec) return false;
    return pa == pb;
}

// Lightweight non-blocking probe of optional Python features (e.g. "examples")
// against an active runner Python interpreter when it is not the managed
// environment already probed by AgentSettings. All worker threads are joinable
// and joined on completion or shutdown so no thread or child process outlives
// the application.
struct DemoFeatureProbe {
    struct Shared {
        std::mutex m;
        std::atomic<bool> cancel{false};
        std::atomic<bool> done{false};
        std::map<std::string, bool> installed;
    };

    struct Worker {
        std::shared_ptr<Shared> shared;
        std::thread thread;
    };

    Worker active;
    std::vector<Worker> retired;
    bool probed = false;
    std::string probed_python;
    std::map<std::string, bool> installed;

    DemoFeatureProbe() = default;
    DemoFeatureProbe(const DemoFeatureProbe&) = delete;
    DemoFeatureProbe& operator=(const DemoFeatureProbe&) = delete;
    ~DemoFeatureProbe() { shutdown(); }

    void reap_retired() {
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

    void cancel_inflight() {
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

    void shutdown() {
        if (active.shared) active.shared->cancel.store(true, std::memory_order_release);
        if (active.thread.joinable()) active.thread.join();
        active = Worker{};
        for (Worker& w : retired) {
            if (w.shared) w.shared->cancel.store(true, std::memory_order_release);
            if (w.thread.joinable()) w.thread.join();
        }
        retired.clear();
    }

    void start(const std::string& python_exe) {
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

    bool busy() const {
        return active.shared != nullptr;
    }

    void frame() {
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
};

}  // namespace
#endif
