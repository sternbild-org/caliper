// Maintain the list of recent workspaces.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

    // A demo's own workspace (under demos/ in the app-data folder), which does
    // not enter the recent projects.
    static bool demo_workspace(const std::string& dir) {
        const std::filesystem::path root = std::filesystem::path(caliper::demo_workspaces_root()).lexically_normal();
        const std::filesystem::path rel = std::filesystem::path(dir).lexically_normal().lexically_relative(root);
        return !rel.empty() && *rel.begin() != ".." && *rel.begin() != ".";
    }

    // Puts the workspace's folder first on the recent projects, unless it is a
    // demo's own workspace.
    void remember_project(const std::string& dir) {
        recorded_project_ = dir;
        if (dir.empty() || demo_workspace(dir)) return;
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::system_clock::now().time_since_epoch()).count();
        queue_recent_update(dir, static_cast<int64_t>(now), false);
    }

    struct RecentUpdate {
        std::string folder;
        int64_t opened = 0;
        bool remove = false;
    };

    struct RecentUpdates {
        explicit RecentUpdates(const caliper_host::RecentProjects& value) : projects(value), worker([this] { run(); }) {}

        ~RecentUpdates() {
            {
                std::lock_guard<std::mutex> lock(mutex);
                stopping = true;
            }
            wake.notify_one();
            worker.join();
        }

        void run() {
            std::unique_lock<std::mutex> lock(mutex);
            for (;;) {
                wake.wait(lock, [this] { return stopping || (ready && !pending.empty()); });
                if (stopping) return;
                const RecentUpdate update = pending.front();
                lock.unlock();
                std::string why;
                bool busy = false;
                const bool ok = update.remove ? projects.remove(update.folder, &why, &busy)
                                              : projects.add(update.folder, update.opened, &why, &busy);
                lock.lock();
                if (busy) {
                    // The next frame can retry. On quit, a held lock must not
                    // delay shutdown or let later updates overtake this one.
                    ready = false;
                    continue;
                }
                pending.pop_front();
                completed.emplace_back(projects, ok ? std::string() : std::move(why));
            }
        }

        std::mutex mutex;
        std::condition_variable wake;
        caliper_host::RecentProjects projects;
        std::deque<RecentUpdate> pending;
        std::deque<std::pair<caliper_host::RecentProjects, std::string>> completed;
        bool ready = true;
        bool stopping = false;
        std::thread worker;
    };

    void queue_recent_update(const std::string& folder, int64_t opened, bool remove) {
        if (!recent_updates_) recent_updates_ = std::make_unique<RecentUpdates>(recent_projects_);
        {
            std::lock_guard<std::mutex> lock(recent_updates_->mutex);
            recent_updates_->pending.push_back({folder, opened, remove});
        }
        recent_updates_->wake.notify_one();
    }

    void poll_recent_updates() {
        if (!recent_updates_) return;
        std::deque<std::pair<caliper_host::RecentProjects, std::string>> done;
        bool retry = false;
        {
            std::lock_guard<std::mutex> lock(recent_updates_->mutex);
            done.swap(recent_updates_->completed);
            retry = !recent_updates_->ready && !glfwWindowShouldClose(window_);
            if (retry) recent_updates_->ready = true;
        }
        if (retry) recent_updates_->wake.notify_one();
        for (auto& result : done) {
            recent_projects_ = std::move(result.first);
            if (!result.second.empty()) landing_.log("recent projects not saved", "recent-projects.json", result.second);
        }
    }

    bool recent_updates_pending() const {
        if (!recent_updates_) return false;
        std::lock_guard<std::mutex> lock(recent_updates_->mutex);
        return recent_updates_->ready && !recent_updates_->pending.empty();
    }
