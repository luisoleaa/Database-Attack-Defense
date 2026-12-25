#pragma once

#include <cstddef>
#include <map>
#include <vector>

#include "raft/types.h"
#include "sim/disk.h"

namespace sim {

// Watches the whole cluster from outside and throws std::logic_error as soon as a
// safety rule breaks. Nodes never see this class. Each function is called right after
// the thing it checks has changed, which covers every step without rechecking
// everything. Names in quotes are from Figure 3 of the paper.
class Invariants {
  public:
    using Disks = std::map<raft::NodeId, Disk>;

    // Keeps a reference: the disks must outlive this object.
    explicit Invariants(const Disks& disks) : disks_(disks) {}

    // A saved term never goes down, and a saved vote never changes within a term (5.2).
    void state_saved(const raft::HardState& before, const raft::HardState& after) const;

    // "Log Matching", and committed entries stay on a majority of disks. Entries from
    // from_index on are new.
    void log_saved(raft::NodeId node, raft::Index from_index) const;

    // "Election Safety" and "Leader Completeness". True the first time a leader is seen.
    bool leader_seen(raft::NodeId node, raft::Term term);

    // Section 5.4.2: a leader commits older entries only along with one from its own
    // term. Breaking this does damage only after a rare chain of events (Figure 8), so
    // check the rule itself instead of waiting for the damage.
    void leader_committed(const raft::LogEntry& newest, raft::Term leader_term) const;

    // "State Machine Safety": every node applies the same entries in the same order.
    void applied(raft::NodeId node, const raft::LogEntry& entry, raft::Term node_term);

    // A restarted node applies its log again from the start.
    void restarted(raft::NodeId node) { applied_count_[node] = 0; }

    std::size_t committed_count() const { return committed_.size(); }

  private:
    struct Committed {
        raft::LogEntry entry;
        raft::Term known_by_term = 0;  // It was committed in this term or an earlier one.
    };

    void check_committed_is_durable() const;

    const Disks& disks_;
    std::map<raft::Term, raft::NodeId> leaders_;
    std::vector<Committed> committed_;  // The one true history.
    std::map<raft::NodeId, raft::Index> applied_count_;
};

}  // namespace sim
