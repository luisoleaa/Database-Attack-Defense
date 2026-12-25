#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <ostream>
#include <set>
#include <string>

#include "raft/node.h"
#include "raft/random.h"
#include "sim/disk.h"
#include "sim/invariants.h"
#include "sim/network.h"
#include "sim/trace.h"

namespace sim {

// How often things go wrong, in chances out of 1000. Every seed gets its own mix, so
// some runs have heavy message loss and others mostly crashes.
struct Faults {
    std::uint64_t drop = 0;        // Per message.
    std::uint64_t duplicate = 0;   // Per message.
    std::uint64_t max_delay = 1;   // In rounds, not a chance. Random delays reorder messages.
    std::uint64_t very_late = 0;   // Per message: takes up to 150 rounds, spanning several terms.
    std::uint64_t slow_clock = 0;  // Per node per round: the node misses a tick.
    std::uint64_t crash = 0;       // Per input a node handles.
    std::uint64_t restart = 0;     // Per crashed node per round.
    std::uint64_t partition = 0;   // Per round.
    std::uint64_t heal = 0;        // Per round, while partitioned.
};

// Counts of what happened, to prove that a run really tested something.
struct Stats {
    std::uint64_t leaders = 0;
    std::uint64_t committed = 0;
    std::uint64_t crashes = 0;
    std::uint64_t partitions = 0;
    std::uint64_t dropped = 0;
    std::uint64_t duplicated = 0;
    std::uint64_t entries_overwritten = 0;
};

// Five Raft nodes in one process, with a fake clock, network and disks. Everything
// that happens is decided by the seed.
class Simulator {
  public:
    // Pass a stream to print the trace, or nullptr.
    Simulator(std::uint64_t seed, std::ostream* trace_output);

    // invariants_ refers to disks_, so a copy would watch the wrong disks.
    Simulator(const Simulator&) = delete;
    Simulator& operator=(const Simulator&) = delete;

    void round();       // One unit of time.
    void end_faults();  // Restarts every node and makes the network reliable.

    // Offers a command to every node that believes it is the leader.
    void propose(const std::string& command);

    // True if all nodes are running and have applied this command.
    bool applied_everywhere(const std::string& command) const;

    Stats stats() const;
    std::uint64_t trace_hash() const { return trace_.hash(); }

  private:
    bool chance(std::uint64_t out_of_1000);
    void change_partition();
    void handle_output(raft::NodeId id, const raft::Output& output);
    void send(const raft::Message& message);
    std::uint64_t random_delay();
    void crash(raft::NodeId id);
    void restart(raft::NodeId id);

    std::uint64_t now_ = 0;
    std::uint64_t next_command_ = 1;
    std::uint64_t max_entries_per_append_ = 0;  // Chosen by the seed. Small, to split up logs.
    raft::Random random_;
    Faults faults_;
    bool partitioned_ = false;
    Trace trace_;
    Stats stats_;

    // std::map, not unordered_map, so that loops always visit nodes in the same order.
    std::map<raft::NodeId, Disk> disks_;                       // Survive crashes.
    std::map<raft::NodeId, std::optional<raft::Node>> nodes_;  // Empty while crashed.
    std::map<raft::NodeId, std::set<std::string>> applied_;    // Commands, by node.
    Network network_;
    Invariants invariants_;
};

struct RunResult {
    std::optional<std::string> failure;  // Empty means the seed passed.
    std::uint64_t rounds = 0;
    std::uint64_t trace_hash = 0;
    Stats stats;
};

// Runs a full scenario: faults, then recovery.
RunResult run_seed(std::uint64_t seed, std::ostream* trace_output = nullptr);

}  // namespace sim
