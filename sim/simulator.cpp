#include "sim/simulator.h"

#include <cstddef>
#include <stdexcept>

#include "raft/require.h"

namespace sim {

namespace {

constexpr raft::NodeId cluster_size = 5;
constexpr std::uint64_t fault_rounds = 500;
constexpr std::uint64_t recovery_rounds = 1000;
constexpr std::uint64_t longest_delay = 150;
constexpr std::uint64_t command_chance = 200;  // Out of 1000, per round.

}  // namespace

Simulator::Simulator(std::uint64_t seed, std::ostream* trace_output)
    : random_(seed), trace_(trace_output), invariants_(disks_) {
    faults_.drop = random_.between(0, 300);
    faults_.duplicate = random_.between(0, 200);
    faults_.max_delay = random_.between(1, 15);
    faults_.very_late = random_.between(0, 20);
    faults_.slow_clock = random_.between(0, 200);
    faults_.crash = random_.between(0, 5);
    faults_.restart = random_.between(10, 100);
    faults_.partition = random_.between(0, 20);
    faults_.heal = random_.between(10, 50);
    max_entries_per_append_ = random_.between(1, 8);
    for (raft::NodeId id = 1; id <= cluster_size; ++id) {
        disks_[id];  // Creates an empty disk.
    }
    for (raft::NodeId id = 1; id <= cluster_size; ++id) {
        restart(id);
    }
}

void Simulator::round() {
    ++now_;
    for (auto& [id, node] : nodes_) {
        if (!node && chance(faults_.restart)) {
            restart(id);
        }
    }
    change_partition();

    while (const std::optional<raft::Message> message = network_.take_due(now_)) {
        std::optional<raft::Node>& target = nodes_.at(message->to);
        if (!target || !network_.connected(message->from, message->to)) {
            trace_.message(now_, "lost", *message);
            continue;
        }
        trace_.message(now_, "deliver", *message);
        handle_output(message->to, target->step(*message));
    }

    for (auto& [id, node] : nodes_) {
        if (node && !chance(faults_.slow_clock)) {
            handle_output(id, node->tick());
        }
    }

    if (chance(command_chance)) {
        propose("command " + std::to_string(next_command_));
        ++next_command_;
    }
}

void Simulator::end_faults() {
    trace_.event(now_, "faults end", {});
    faults_ = Faults{};
    network_.heal();
    partitioned_ = false;
    for (auto& [id, node] : nodes_) {
        if (!node) {
            restart(id);
        }
    }
}

void Simulator::propose(const std::string& command) {
    // An isolated old leader may still believe it leads. Offering it commands too
    // creates entries that must later be overwritten.
    for (auto& [id, node] : nodes_) {
        if (node && node->role() == raft::Role::Leader) {
            const raft::ProposeResult result = node->propose(command);
            raft::require(result.index.has_value(), "a leader refused a command");
            trace_.event(now_, "propose", {{"node", id}, {"index", *result.index}});
            handle_output(id, result.output);
        }
    }
}

bool Simulator::applied_everywhere(const std::string& command) const {
    for (const auto& [id, node] : nodes_) {
        if (!node || !applied_.at(id).contains(command)) {
            return false;
        }
    }
    return true;
}

Stats Simulator::stats() const {
    Stats stats = stats_;
    stats.committed = invariants_.committed_count();
    return stats;
}

bool Simulator::chance(std::uint64_t out_of_1000) {
    return random_.between(1, 1000) <= out_of_1000;
}

void Simulator::change_partition() {
    if (partitioned_ && chance(faults_.heal)) {
        network_.heal();
        partitioned_ = false;
        trace_.event(now_, "heal", {});
    } else if (chance(faults_.partition)) {
        // Each node picks a side at random.
        std::set<raft::NodeId> group;
        Trace::Fields fields;
        for (const auto& [id, disk] : disks_) {
            if (chance(500)) {
                group.insert(id);
                fields.emplace_back("node", id);
            }
        }
        network_.partition(group);
        partitioned_ = true;
        ++stats_.partitions;
        trace_.event(now_, "partition", fields);
    }
}

// Follows the order required by raft::Output: save and sync, send, apply. A crash can
// strike between any two of those, or after only some messages were sent.
void Simulator::handle_output(raft::NodeId id, const raft::Output& output) {
    enum class CrashPoint { BeforeWrite, BeforeSync, BeforeSend, WhileSending, Never };
    CrashPoint crash_point = CrashPoint::Never;
    if (chance(faults_.crash)) {
        crash_point = static_cast<CrashPoint>(random_.between(0, 3));
    }

    if (crash_point == CrashPoint::BeforeWrite) {
        crash(id);
        return;
    }
    Disk& disk = disks_.at(id);
    disk.write(output.hard_state, output.log_change);
    if (crash_point == CrashPoint::BeforeSync) {
        crash(id);
        return;
    }
    const raft::HardState state_before = disk.state();
    const std::size_t log_size_before = disk.log().size();
    disk.sync();

    const raft::Node& node = *nodes_.at(id);
    if (output.hard_state) {
        invariants_.state_saved(state_before, disk.state());
    }
    if (output.log_change) {
        if (output.log_change->from_index <= log_size_before) {
            stats_.entries_overwritten += log_size_before - output.log_change->from_index + 1;
        }
        invariants_.log_saved(id);
        trace_.event(now_, "save log",
                     {{"node", id},
                      {"from_index", output.log_change->from_index},
                      {"last_index", disk.log().size()}});
    }
    // The node must have told us about everything it changed.
    raft::require(disk.state() == raft::HardState{node.term(), node.voted_for()} &&
                      disk.log().size() == node.log().last_index(),
                  "node changed its state without asking to save it");
    if (node.role() == raft::Role::Leader && invariants_.leader_seen(id, node.term())) {
        ++stats_.leaders;
        trace_.event(now_, "leader", {{"node", id}, {"term", node.term()}});
    }

    if (crash_point == CrashPoint::BeforeSend) {
        crash(id);
        return;
    }
    std::size_t send_count = output.messages.size();
    if (crash_point == CrashPoint::WhileSending) {
        send_count = static_cast<std::size_t>(random_.between(0, send_count));
    }
    for (std::size_t i = 0; i < send_count; ++i) {
        send(output.messages[i]);
    }
    if (crash_point == CrashPoint::WhileSending) {
        crash(id);
        return;
    }

    if (node.role() == raft::Role::Leader && !output.committed.empty()) {
        invariants_.leader_committed(output.committed.back(), node.term());
    }
    for (const raft::LogEntry& entry : output.committed) {
        invariants_.applied(id, entry, node.term());
        applied_[id].insert(entry.command);
        trace_.event(now_, "apply", {{"node", id}, {"index", entry.index}, {"term", entry.term}});
    }
}

void Simulator::send(const raft::Message& message) {
    if (chance(faults_.drop)) {
        ++stats_.dropped;
        trace_.message(now_, "drop", message);
        return;
    }
    network_.send(message, now_ + random_delay());
    if (chance(faults_.duplicate)) {
        ++stats_.duplicated;
        network_.send(message, now_ + random_delay());
    }
}

std::uint64_t Simulator::random_delay() {
    if (chance(faults_.very_late)) {
        return random_.between(1, longest_delay);
    }
    return random_.between(1, faults_.max_delay);
}

void Simulator::crash(raft::NodeId id) {
    ++stats_.crashes;
    trace_.event(now_, "crash", {{"node", id}});
    disks_.at(id).crash();
    nodes_.at(id).reset();  // Everything in memory is gone.
}

void Simulator::restart(raft::NodeId id) {
    trace_.event(now_, "start", {{"node", id}});
    raft::Config config;
    config.id = id;
    config.seed = random_.next();
    config.max_entries_per_append = max_entries_per_append_;
    for (const auto& [other, disk] : disks_) {
        if (other != id) {
            config.peers.push_back(other);
        }
    }
    const Disk& disk = disks_.at(id);
    nodes_[id].emplace(config, disk.state(), disk.log());
    applied_[id].clear();
    invariants_.restarted(id);
}

RunResult run_seed(std::uint64_t seed, std::ostream* trace_output) {
    Simulator simulator(seed, trace_output);
    RunResult result;
    try {
        for (std::uint64_t i = 0; i < fault_rounds; ++i) {
            simulator.round();
            ++result.rounds;
        }
        simulator.end_faults();
        // Liveness: once faults stop, a new write must reach every node. Offer it again
        // now and then, because the first leader we ask may be an outdated one.
        const std::string final_command = "after recovery";
        bool recovered = false;
        for (std::uint64_t i = 0; i < recovery_rounds && !recovered; ++i) {
            if (i % 50 == 0) {
                simulator.propose(final_command);
            }
            simulator.round();
            ++result.rounds;
            recovered = simulator.applied_everywhere(final_command);
        }
        raft::require(recovered, "cluster did not recover after faults stopped");
    } catch (const std::logic_error& error) {
        result.failure = error.what();
    }
    result.trace_hash = simulator.trace_hash();
    result.stats = simulator.stats();
    return result;
}

}  // namespace sim
