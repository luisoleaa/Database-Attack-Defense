// The functions the web page calls. The page only draws and forwards clicks. Everything
// that happens to the cluster is decided here, by the same simulator the fuzzer runs.

#include <emscripten/emscripten.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "kv/command.h"
#include "sim/seed_run.h"
#include "sim/simulator.h"

namespace {

constexpr raft::Index entries_shown = 12;
constexpr std::size_t requests_shown = 6;

// Exactly one of these is in use. A page has one demo, so globals are fine here.
std::optional<sim::Simulator> playground;  // You are in control.
std::optional<sim::SeedRun> replay;        // A seed is in control.
std::string playground_failure;
std::string state_text;  // Keeps the text alive while JavaScript reads it.

const sim::Simulator& current() { return replay ? replay->simulator() : *playground; }

// Runs one action in the playground, and remembers any broken rule.
template <typename Action>
void act(Action action) {
    if (!playground || !playground_failure.empty()) {
        return;
    }
    try {
        action(*playground);
    } catch (const std::logic_error& error) {
        playground_failure = error.what();
    }
}

std::string quoted(std::string_view text) {
    std::ostringstream out;
    out << '"';
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out << '\\' << c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c);
        } else {
            out << c;
        }
    }
    out << '"';
    return out.str();
}

std::string describe(const kv::Command& command) {
    switch (command.operation) {
        case kv::Operation::Get:
            return "read " + command.key;
        case kv::Operation::Set:
            return command.key + "=" + command.value;
        case kv::Operation::Delete:
            return "delete " + command.key;
        case kv::Operation::Cas:
            return command.key + "?=" + command.value;
    }
    return "";
}

std::string_view role_name(raft::Role role) {
    switch (role) {
        case raft::Role::Follower:
            return "follower";
        case raft::Role::Candidate:
            return "candidate";
        case raft::Role::Leader:
            return "leader";
    }
    return "";
}

std::string_view kind(const raft::VoteRequest&) { return "vote-request"; }
std::string_view kind(const raft::VoteReply& reply) { return reply.granted ? "vote" : "refusal"; }
std::string_view kind(const raft::AppendRequest& request) {
    return request.entries.empty() ? "heartbeat" : "entries";
}
std::string_view kind(const raft::AppendReply& reply) { return reply.success ? "ack" : "refusal"; }

void write_node(std::ostream& out, const sim::Simulator& simulator, raft::NodeId id,
                raft::Index first_shown) {
    const std::optional<raft::Node>& node = simulator.nodes().at(id);
    const sim::Disk& disk = simulator.disk(id);
    out << "{\"id\":" << id << ",\"up\":" << (node ? "true" : "false")
        << ",\"role\":" << quoted(node ? role_name(node->role()) : "down")
        << ",\"term\":" << disk.state().term << ",\"commit\":" << (node ? node->commit_index() : 0)
        << ",\"size\":" << disk.log().size() << ",\"log\":[";
    for (raft::Index index = first_shown; index <= disk.log().size(); ++index) {
        const raft::LogEntry& entry = disk.log()[static_cast<std::size_t>(index - 1)];
        std::string label = "(start)";
        if (entry.kind == raft::EntryKind::Command) {
            const std::optional<kv::Command> command = kv::decode(entry.command);
            label = command ? describe(*command) : "?";
        }
        out << (index == first_shown ? "" : ",") << "{\"index\":" << index
            << ",\"term\":" << entry.term << ",\"text\":" << quoted(label) << '}';
    }
    out << "],\"data\":{";
    bool first = true;
    for (const auto& [key, value] : simulator.store(id).data()) {
        out << (first ? "" : ",") << quoted(key) << ':' << quoted(value);
        first = false;
    }
    out << "}}";
}

void write_requests(std::ostream& out, const std::vector<check::Observation>& history) {
    const std::size_t count = std::min(history.size(), requests_shown);
    for (std::size_t i = 0; i < count; ++i) {
        const check::Observation& seen = history[history.size() - 1 - i];  // Newest first.
        out << (i == 0 ? "" : ",") << "{\"text\":" << quoted(describe(seen.command))
            << ",\"done\":" << (seen.finished ? "true" : "false")
            << ",\"read\":" << (seen.command.operation == kv::Operation::Get ? "true" : "false");
        if (seen.result) {
            out << ",\"ok\":" << (seen.result->ok ? "true" : "false");
            if (seen.result->value) {
                out << ",\"value\":" << quoted(*seen.result->value);
            }
        }
        out << '}';
    }
}

std::string write_state() {
    const sim::Simulator& simulator = current();
    std::ostringstream out;
    out << "{\"round\":" << simulator.now() << ",\"nodes\":[";
    std::size_t longest = 0;
    for (const auto& [id, node] : simulator.nodes()) {
        longest = std::max(longest, simulator.disk(id).log().size());
    }
    // All nodes show the same range of indexes, so their logs line up.
    const raft::Index first_shown = longest > entries_shown ? longest - entries_shown + 1 : 1;
    for (const auto& [id, node] : simulator.nodes()) {
        out << (id == 1 ? "" : ",");
        write_node(out, simulator, id, first_shown);
    }
    out << "],\"firstShown\":" << first_shown << ",\"messages\":[";
    bool first = true;
    for (const auto& [when, flight] : simulator.network().in_flight().items()) {
        const raft::Message& message = flight.message;
        out << (first ? "" : ",") << "{\"from\":" << message.from << ",\"to\":" << message.to
            << ",\"term\":" << message.term << ",\"kind\":"
            << quoted(std::visit([](const auto& body) { return kind(body); }, message.body))
            << ",\"sent\":" << flight.sent_at << ",\"arrives\":" << when.first << ",\"connected\":"
            << (simulator.network().connected(message.from, message.to) ? "true" : "false") << '}';
        first = false;
    }
    out << "],\"cut\":[";  // Nodes that cannot reach node 1.
    first = true;
    for (const auto& [id, node] : simulator.nodes()) {
        if (!simulator.network().connected(1, id)) {
            out << (first ? "" : ",") << id;
            first = false;
        }
    }
    const sim::Stats stats = simulator.stats();
    out << "],\"requests\":[";
    write_requests(out, simulator.history());
    out << "],\"committed\":" << stats.committed << ",\"crashes\":" << stats.crashes
        << ",\"answered\":" << stats.requests_answered << ",\"unknown\":" << stats.requests_unknown
        << ",\"replay\":" << (replay ? "true" : "false");
    std::string failure = playground_failure;
    if (replay) {
        const sim::RunResult result = replay->result();
        failure = result.failure.value_or("");
        out << ",\"phase\":" << static_cast<int>(replay->phase()) << ",\"hash\":\"" << std::hex
            << std::setw(16) << std::setfill('0') << result.trace_hash << std::dec << '"';
    }
    out << ",\"failure\":" << quoted(failure) << '}';
    return out.str();
}

}  // namespace

extern "C" {

// Slower timing than the fuzzer uses, so that people can follow the messages.
EMSCRIPTEN_KEEPALIVE void demo_play(std::uint32_t seed) {
    sim::Settings settings;
    settings.faults.min_delay = 5;
    settings.faults.max_delay = 8;
    settings.heartbeat_interval = 12;
    settings.election_timeout_min = 45;
    settings.election_timeout_max = 85;
    settings.client_retry_interval = 60;
    settings.automatic_clients = 0;
    replay.reset();
    playground_failure.clear();
    playground.emplace(seed, nullptr, settings);
}

// Exactly the run that "fuzz --seed <seed>" does.
EMSCRIPTEN_KEEPALIVE void demo_replay(std::uint32_t seed) {
    playground.reset();
    playground_failure.clear();
    replay.emplace(seed);
}

EMSCRIPTEN_KEEPALIVE void demo_step() {
    if (replay) {
        replay->step();
    } else {
        act([](sim::Simulator& simulator) { simulator.round(); });
    }
}

EMSCRIPTEN_KEEPALIVE void demo_crash(std::uint32_t id) {
    act([&](sim::Simulator& simulator) { simulator.crash(id); });
}

EMSCRIPTEN_KEEPALIVE void demo_restart(std::uint32_t id) {
    act([&](sim::Simulator& simulator) { simulator.restart(id); });
}

// Bit n of the mask puts node n in the second group. 0 reconnects everyone.
EMSCRIPTEN_KEEPALIVE void demo_partition(std::uint32_t mask) {
    act([&](sim::Simulator& simulator) {
        std::set<raft::NodeId> group;
        for (const auto& [id, node] : simulator.nodes()) {
            if ((mask >> id & 1U) != 0) {
                group.insert(id);
            }
        }
        simulator.partition(group);
    });
}

EMSCRIPTEN_KEEPALIVE void demo_write(const char* key, const char* value) {
    act([&](sim::Simulator& simulator) { simulator.submit(kv::Operation::Set, key, value); });
}

EMSCRIPTEN_KEEPALIVE void demo_read(const char* key) {
    act([&](sim::Simulator& simulator) { simulator.submit(kv::Operation::Get, key, ""); });
}

EMSCRIPTEN_KEEPALIVE const char* demo_state() {
    state_text = write_state();
    return state_text.c_str();
}

}  // extern "C"
