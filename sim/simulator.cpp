#include "sim/simulator.h"

#include <cstddef>
#include <stdexcept>

#include "raft/require.h"

namespace sim {

namespace {

constexpr raft::NodeId cluster_size = 5;
constexpr std::uint64_t longest_delay = 150;

// Every seed gets its own mix of faults.
Settings random_settings(raft::Random& random) {
    Settings settings;
    Faults& faults = settings.faults;
    faults.drop = random.between(0, 300);
    faults.duplicate = random.between(0, 200);
    faults.max_delay = random.between(1, 15);
    faults.very_late = random.between(0, 20);
    faults.slow_clock = random.between(0, 200);
    faults.crash = random.between(0, 5);
    faults.restart = random.between(10, 100);
    faults.partition = random.between(0, 20);
    faults.heal = random.between(10, 50);
    settings.max_entries_per_append = random.between(1, 8);  // Small, to split up logs.
    return settings;
}

}  // namespace

Simulator::Simulator(std::uint64_t seed, std::ostream* trace_output,
                     const std::optional<Settings>& settings)
    : random_(seed), trace_(trace_output), invariants_(disks_) {
    settings_ = settings ? *settings : random_settings(random_);
    for (raft::NodeId id = 1; id <= cluster_size; ++id) {
        disks_[id];  // Creates an empty disk.
    }
    for (raft::NodeId id = 1; id <= cluster_size; ++id) {
        restart(id);
    }
    const bool automatic = settings_.automatic_clients > 0;
    const kv::ClientId client_count = automatic ? settings_.automatic_clients : 1;
    for (kv::ClientId id = 1; id <= client_count; ++id) {
        clients_.emplace_back(id, cluster_size, automatic, settings_.client_retry_interval);
    }
}

void Simulator::round() {
    ++now_;
    for (auto& [id, node] : nodes_) {
        if (!node && chance(settings_.faults.restart)) {
            restart(id);
        }
    }
    change_partition();

    while (const std::optional<Flight> flight = network_.take_due(now_)) {
        const raft::Message* message = &flight->message;
        std::optional<raft::Node>& target = nodes_.at(message->to);
        if (!target || !network_.connected(message->from, message->to)) {
            trace_.message(now_, "lost", *message);
            continue;
        }
        trace_.message(now_, "deliver", *message);
        handle_output(message->to, target->step(*message));
    }

    for (auto& [id, node] : nodes_) {
        if (node && !chance(settings_.faults.slow_clock)) {
            handle_output(id, node->tick());
        }
    }

    run_clients();
}

void Simulator::end_faults() {
    trace_.event(now_, "faults end", {});
    settings_.faults = Faults{};
    network_.heal();
    partitioned_ = false;
    for (auto& [id, node] : nodes_) {
        if (!node) {
            restart(id);
        }
    }
}

void Simulator::run_clients() {
    while (const std::optional<Request> request = requests_.take_due(now_)) {
        handle_request(*request);
    }
    while (const std::optional<Response> response = responses_.take_due(now_)) {
        handle_response(*response);
    }
    for (Client& client : clients_) {
        switch (client.tick(random_)) {
            case Client::Action::Nothing:
                break;
            case Client::Action::Start:
                start_request(client);
                break;
            case Client::Action::Retry:
                send_request(client);
                break;
        }
    }
}

void Simulator::start_request(Client& client) {
    client.set_history_index(history_.size());
    history_.push_back({client.command(), ++history_clock_, std::nullopt, std::nullopt});
    trace_.event(now_, "client starts",
                 {{"client", client.id()},
                  {"request", client.command().request},
                  {"operation", static_cast<std::uint64_t>(client.command().operation)},
                  {"started", history_clock_}});
    send_request(client);
}

void Simulator::submit(kv::Operation operation, std::string key, std::string value) {
    Client& client = clients_.front();
    client.start({client.id(), 0, operation, std::move(key), std::move(value), std::nullopt});
    start_request(client);
}

// Client traffic can be lost, repeated and delayed like any other. Partitions do not
// affect it, so clients can still reach an isolated leader and try to fool it.
void Simulator::send_request(const Client& client) {
    if (chance(settings_.faults.drop)) {
        return;
    }
    const Request request{client.target(), client.command()};
    requests_.add(request, now_ + random_delay());
    if (chance(settings_.faults.duplicate)) {
        requests_.add(request, now_ + random_delay());
    }
}

void Simulator::handle_request(const Request& request) {
    std::optional<raft::Node>& node = nodes_.at(request.to);
    if (!node) {
        return;
    }
    const kv::Command& command = request.command;
    const raft::ProposeResult proposed = node->propose(kv::encode(command));
    if (!proposed.index) {
        send_response({command.client, command.request, std::nullopt, node->leader()});
        return;
    }
    replicas_.at(request.to).wait_for(command.client, command.request);
    trace_.event(now_, "propose",
                 {{"node", request.to},
                  {"index", *proposed.index},
                  {"client", command.client},
                  {"request", command.request}});
    handle_output(request.to, proposed.output);
}

void Simulator::send_response(const Response& response) {
    if (chance(settings_.faults.drop)) {
        return;
    }
    responses_.add(response, now_ + random_delay());
    if (chance(settings_.faults.duplicate)) {
        responses_.add(response, now_ + random_delay());
    }
}

void Simulator::handle_response(const Response& response) {
    Client& client = clients_.at(static_cast<std::size_t>(response.client - 1));
    if (!client.is_waiting_for(response.request)) {
        return;  // A duplicate, or the client already gave up.
    }
    if (!response.result) {
        client.redirect(response.leader, random_);
        send_request(client);
        return;
    }
    check::Observation& observation = history_.at(client.history_index());
    observation.finished = ++history_clock_;
    observation.result = response.result;
    trace_.event(now_, "client finishes",
                 {{"client", response.client},
                  {"request", response.request},
                  {"ok", response.result->ok ? 1U : 0U},
                  {"finished", history_clock_}});
    client.finish(*response.result);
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
    for (const check::Observation& observation : history_) {
        ++(observation.finished ? stats.requests_answered : stats.requests_unknown);
    }
    return stats;
}

bool Simulator::chance(std::uint64_t out_of_1000) {
    return random_.between(1, 1000) <= out_of_1000;
}

void Simulator::change_partition() {
    if (partitioned_ && chance(settings_.faults.heal)) {
        network_.heal();
        partitioned_ = false;
        trace_.event(now_, "heal", {});
    } else if (chance(settings_.faults.partition)) {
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
    if (chance(settings_.faults.crash)) {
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
        invariants_.log_saved(id, output.log_change->from_index);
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
        if (const std::optional<kv::Reply> reply = replicas_.at(id).apply(entry)) {
            send_response({reply->client, reply->request, reply->result, std::nullopt});
        }
        trace_.event(now_, "apply", {{"node", id}, {"index", entry.index}, {"term", entry.term}});
    }
}

void Simulator::send(const raft::Message& message) {
    if (chance(settings_.faults.drop)) {
        ++stats_.dropped;
        trace_.message(now_, "drop", message);
        return;
    }
    network_.send(message, now_, now_ + random_delay());
    if (chance(settings_.faults.duplicate)) {
        ++stats_.duplicated;
        network_.send(message, now_, now_ + random_delay());
    }
}

std::uint64_t Simulator::random_delay() {
    if (chance(settings_.faults.very_late)) {
        return random_.between(1, longest_delay);
    }
    return random_.between(settings_.faults.min_delay, settings_.faults.max_delay);
}

void Simulator::crash(raft::NodeId id) {
    if (!nodes_.at(id)) {
        return;
    }
    ++stats_.crashes;
    trace_.event(now_, "crash", {{"node", id}});
    disks_.at(id).crash();
    nodes_.at(id).reset();  // Everything in memory is gone.
}

void Simulator::restart(raft::NodeId id) {
    if (nodes_[id]) {
        return;
    }
    trace_.event(now_, "start", {{"node", id}});
    raft::Config config;
    config.id = id;
    config.seed = random_.next();
    config.heartbeat_interval = settings_.heartbeat_interval;
    config.election_timeout_min = settings_.election_timeout_min;
    config.election_timeout_max = settings_.election_timeout_max;
    config.max_entries_per_append = settings_.max_entries_per_append;
    for (const auto& [other, disk] : disks_) {
        if (other != id) {
            config.peers.push_back(other);
        }
    }
    const Disk& disk = disks_.at(id);
    nodes_[id].emplace(config, disk.state(), disk.log());
    applied_[id].clear();
    replicas_[id] = kv::Replica{};
    invariants_.restarted(id);
}

}  // namespace sim
