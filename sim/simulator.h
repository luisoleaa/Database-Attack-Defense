#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "check/linearizability.h"
#include "kv/replica.h"
#include "raft/node.h"
#include "raft/random.h"
#include "sim/client.h"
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
    std::uint64_t min_delay = 1;   // In rounds, not a chance.
    std::uint64_t max_delay = 1;   // In rounds, not a chance. Random delays reorder messages.
    std::uint64_t very_late = 0;   // Per message: takes up to 150 rounds, spanning several terms.
    std::uint64_t slow_clock = 0;  // Per node per round: the node misses a tick.
    std::uint64_t crash = 0;       // Per input a node handles.
    std::uint64_t restart = 0;     // Per crashed node per round.
    std::uint64_t partition = 0;   // Per round.
    std::uint64_t heal = 0;        // Per round, while partitioned.
};

struct Settings {
    Faults faults;
    std::uint64_t heartbeat_interval = 2;
    std::uint64_t election_timeout_min = 10;
    std::uint64_t election_timeout_max = 19;
    std::uint64_t max_entries_per_append = 64;
    std::uint64_t client_retry_interval = 20;
    kv::ClientId automatic_clients = 5;  // With 0 there is one client, driven by submit().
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
    std::uint64_t requests_answered = 0;
    std::uint64_t requests_unknown = 0;  // The client gave up, or the run ended first.
};

// Five Raft nodes and their clients in one process, with a fake clock, network and
// disks. Everything
// that happens is decided by the seed.
class Simulator {
  public:
    // Pass a stream to print the trace, or nullptr. Without settings, the seed picks them.
    Simulator(std::uint64_t seed, std::ostream* trace_output,
              const std::optional<Settings>& settings = std::nullopt);

    // invariants_ refers to disks_, so a copy would watch the wrong disks.
    Simulator(const Simulator&) = delete;
    Simulator& operator=(const Simulator&) = delete;

    void round();       // One unit of time.
    void end_faults();  // Restarts every node and makes the network reliable.

    // Controls for the browser demo. Crashing a crashed node or starting a running one
    // does nothing.
    void crash(raft::NodeId id);
    void restart(raft::NodeId id);
    void partition(std::set<raft::NodeId> group) { network_.partition(std::move(group)); }
    void submit(kv::Operation operation, std::string key, std::string value);

    // A look inside, for display only.
    std::uint64_t now() const { return now_; }
    const std::map<raft::NodeId, std::optional<raft::Node>>& nodes() const { return nodes_; }
    const Disk& disk(raft::NodeId id) const { return disks_.at(id); }
    const kv::Store& store(raft::NodeId id) const { return replicas_.at(id).store(); }
    const Network& network() const { return network_; }

    // Offers a command to every node that believes it is the leader.
    void propose(const std::string& command);

    // True if all nodes are running and have applied this command.
    bool applied_everywhere(const std::string& command) const;

    // What each client asked for and saw. This is all the linearizability checker gets.
    const std::vector<check::Observation>& history() const { return history_; }

    Stats stats() const;
    std::uint64_t trace_hash() const { return trace_.hash(); }

  private:
    bool chance(std::uint64_t out_of_1000);
    void change_partition();
    void run_clients();
    void start_request(Client& client);
    void send_request(const Client& client);
    void handle_request(const Request& request);
    void send_response(const Response& response);
    void handle_response(const Response& response);
    void handle_output(raft::NodeId id, const raft::Output& output);
    void send(const raft::Message& message);
    std::uint64_t random_delay();

    std::uint64_t now_ = 0;
    raft::Random random_;
    Settings settings_;
    bool partitioned_ = false;
    Trace trace_;
    Stats stats_;

    // std::map, not unordered_map, so that loops always visit nodes in the same order.
    std::map<raft::NodeId, Disk> disks_;                       // Survive crashes.
    std::map<raft::NodeId, std::optional<raft::Node>> nodes_;  // Empty while crashed.
    std::map<raft::NodeId, std::set<std::string>> applied_;    // Commands, by node.
    std::map<raft::NodeId, kv::Replica> replicas_;  // Rebuilt from the log after a crash.
    Network network_;

    std::vector<Client> clients_;
    DelayQueue<Request> requests_;
    DelayQueue<Response> responses_;
    std::vector<check::Observation> history_;
    std::uint64_t history_clock_ = 0;  // Gives every start and finish its own number.

    Invariants invariants_;
};

}  // namespace sim
