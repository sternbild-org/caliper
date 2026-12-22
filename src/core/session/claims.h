#pragma once
// ClaimTable: the resource claims of the open jobs of one session.
//
// The table belongs to the session sequence. Only the drain reads or writes
// it, thus it has no lock and no call here waits. A job enters at admission
// with the claims of its command row and leaves at its reply. A job starts
// when no earlier open job conflicts with it, so jobs that need the same
// exclusive resource run in the order of their admission. An immediate
// command never enters the table. It asks for the holder of its claims, and
// the drain refuses it as busy when a holder exists. The reason for both
// outcomes is that the session sequence must draw the next frame, so it
// cannot wait for a resource.
#include <core/commands/command.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace caliper_builder {

class ClaimTable {
public:
    // Enters a job in admission order. True when it can start at once.
    bool admit(std::uint64_t job, const ResourceClaims& claims) {
        open_.push_back({job, claims, false});
        open_.back().started = !blocked(open_.size() - 1);
        return open_.back().started;
    }

    bool started(std::uint64_t job) const {
        const auto it = find(job);
        return it != open_.end() && it->started;
    }

    // The first open job that conflicts with these claims, with the resource
    // of the conflict. A waiting job counts, because its turn comes first.
    std::optional<ClaimHolder> holder(const ResourceClaims& claims) const {
        for (const Entry& entry : open_)
            for (std::size_t i = 0; i < kResourceCount; ++i) {
                const ClaimMode mine = claims.modes[i];
                const ClaimMode theirs = entry.claims.modes[i];
                if (mine != ClaimMode::none && theirs != ClaimMode::none &&
                    (mine == ClaimMode::exclusive || theirs == ClaimMode::exclusive))
                    return ClaimHolder{entry.job, static_cast<Resource>(i)};
            }
        return std::nullopt;
    }

    // Ends the claims of a job. Returns the jobs that can start now, in
    // admission order.
    std::vector<std::uint64_t> release(std::uint64_t job) {
        std::vector<std::uint64_t> ready;
        const auto it = find(job);
        if (it == open_.end()) return ready;
        open_.erase(it);
        for (std::size_t i = 0; i < open_.size(); ++i) {
            if (open_[i].started || blocked(i)) continue;
            open_[i].started = true;
            ready.push_back(open_[i].job);
        }
        return ready;
    }

private:
    struct Entry {
        std::uint64_t job = 0;
        ResourceClaims claims;
        bool started = false;
    };

    std::vector<Entry>::const_iterator find(std::uint64_t job) const {
        return std::find_if(open_.begin(), open_.end(), [&](const Entry& e) { return e.job == job; });
    }

    // An earlier job has the earlier turn, whether it runs or still waits.
    bool blocked(std::size_t index) const {
        for (std::size_t i = 0; i < index; ++i)
            if (open_[i].claims.conflicts(open_[index].claims)) return true;
        return false;
    }

    std::vector<Entry> open_;
};

}  // namespace caliper_builder
