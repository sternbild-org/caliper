#pragma once
// What the own commands of a window asked for. A window draws the frame that its session published. Its
// commands wait in the queue of the session, thus the newest frame can be older than the last input of the
// person. For each key the window keeps the value that its newest command asked for, and it reads this value
// in place of the value of the frame. It ends when:
//   - a frame includes the command, also when that frame has another value;
//   - the session refused the command, or no answer came;
//   - the document or the run changes (clear).
// The keys are "state:<id>" and "cursor". One draw can record a key more than once, and the last one counts.
#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace caliper_host {

class AskedValues {
public:
    static std::string state(const std::string& id) { return "state:" + id; }

    // The window sends `command`, which asks for `value`. The number is CommandInvocation::window_command.
    void record(const std::string& key, nlohmann::json value, std::uint64_t command) {
        entries_[key] = {std::move(value), command, {}};
    }

    // The answer of `command`: its place in the order of the completed commands (CommandResult::completed), or
    // nothing when the session did not take it. An answer of an earlier command of the key changes nothing.
    // Returns the key and the value that the session did not take.
    std::optional<std::pair<std::string, nlohmann::json>> answer(std::uint64_t command,
                                                                 std::optional<std::uint64_t> completed) {
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->second.command != command) continue;
            if (completed && *completed > shown_) {
                it->second.completed = completed;
                return {};
            }
            std::pair<std::string, nlohmann::json> ended{it->first, std::move(it->second.value)};
            entries_.erase(it);
            if (completed) return {};
            return ended;
        }
        return {};
    }

    // The window shows a frame that includes each command up to `completed`.
    void show(std::uint64_t completed) {
        shown_ = completed;
        for (auto it = entries_.begin(); it != entries_.end();)
            it = it->second.completed && *it->second.completed <= completed ? entries_.erase(it) : std::next(it);
    }

    // The asked value of `key`, or null when the frame has the newest one.
    const nlohmann::json* asked(const std::string& key) const {
        const auto it = entries_.find(key);
        return it == entries_.end() ? nullptr : &it->second.value;
    }

    void clear() { entries_.clear(); }

private:
    struct Entry {
        nlohmann::json value;
        std::uint64_t command = 0;
        std::optional<std::uint64_t> completed;
    };
    std::map<std::string, Entry> entries_;
    std::uint64_t shown_ = 0;
};

}  // namespace caliper_host
