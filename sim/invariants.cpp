#include "sim/invariants.h"

#include <algorithm>

#include "raft/require.h"

namespace sim {

using raft::require;

void Invariants::state_saved(const raft::HardState& before, const raft::HardState& after) const {
    require(after.term >= before.term, "saved term went down");
    if (after.term == before.term && before.voted_for) {
        require(after.voted_for == before.voted_for, "saved vote changed within a term");
    }
}

void Invariants::log_saved(raft::NodeId node, raft::Index from_index) const {
    const std::vector<raft::LogEntry>& mine = disks_.at(node).log();
    for (const auto& [other, disk] : disks_) {
        if (other == node) {
            continue;
        }
        const std::vector<raft::LogEntry>& theirs = disk.log();
        const std::size_t shared = std::min(mine.size(), theirs.size());
        // Only new entries can break the rule. Where both logs have the same term at an
        // index, the entries must be equal and so must the terms just before them. Every
        // earlier entry passed this same check, so the whole logs match up to there.
        for (std::size_t i = static_cast<std::size_t>(from_index - 1); i < shared; ++i) {
            if (mine[i].term == theirs[i].term) {
                require(mine[i] == theirs[i] && (i == 0 || mine[i - 1].term == theirs[i - 1].term),
                        "Log Matching: logs differ before a shared entry");
            }
        }
    }
    check_committed_is_durable();
}

bool Invariants::leader_seen(raft::NodeId node, raft::Term term) {
    const auto [found, is_new] = leaders_.emplace(term, node);
    require(found->second == node, "Election Safety: two leaders in one term");
    if (!is_new) {
        return false;
    }
    // Only entries committed in earlier terms count. Delayed votes can still elect a
    // leader for an old term after a newer one has committed entries. That is
    // harmless, because the old leader can no longer reach a majority.
    const std::vector<raft::LogEntry>& log = disks_.at(node).log();
    for (std::size_t i = 0; i < committed_.size(); ++i) {
        if (committed_[i].known_by_term < term) {
            require(i < log.size() && log[i] == committed_[i].entry,
                    "Leader Completeness: new leader is missing a committed entry");
        }
    }
    return true;
}

void Invariants::leader_committed(const raft::LogEntry& newest, raft::Term leader_term) const {
    require(newest.term == leader_term, "leader committed an older term's entry by itself");
}

void Invariants::applied(raft::NodeId node, const raft::LogEntry& entry, raft::Term node_term) {
    raft::Index& count = applied_count_[node];
    require(entry.index == count + 1, "entries applied out of order");
    ++count;
    if (count <= committed_.size()) {
        require(entry == committed_[static_cast<std::size_t>(count - 1)].entry,
                "State Machine Safety: nodes applied different entries at one index");
        return;
    }
    committed_.push_back({entry, node_term});
    check_committed_is_durable();
}

void Invariants::check_committed_is_durable() const {
    if (committed_.empty()) {
        return;
    }
    // Checking the newest is enough: by Log Matching, a log that has it also has
    // every committed entry before it.
    const std::size_t last = committed_.size() - 1;
    std::size_t copies = 0;
    for (const auto& [id, disk] : disks_) {
        if (last < disk.log().size() && disk.log()[last] == committed_[last].entry) {
            ++copies;
        }
    }
    require(copies > disks_.size() / 2, "a committed entry is not on a majority of disks");
}

}  // namespace sim
