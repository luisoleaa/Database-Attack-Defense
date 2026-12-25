#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "raft/node.h"

namespace raft::test {

inline Config config_for(NodeId id, NodeId cluster_size = 5) {
    Config config;
    config.id = id;
    config.seed = id;
    for (NodeId other = 1; other <= cluster_size; ++other) {
        if (other != id) {
            config.peers.push_back(other);
        }
    }
    return config;
}

inline LogEntry entry(Term term, Index index, std::string command = "x") {
    return LogEntry{term, index, EntryKind::Command, std::move(command)};
}

// Finds the bodies of one type, such as all VoteReply messages, in an output.
template <typename Body>
std::vector<Body> bodies(const Output& output) {
    std::vector<Body> found;
    for (const Message& message : output.messages) {
        if (const Body* body = std::get_if<Body>(&message.body)) {
            found.push_back(*body);
        }
    }
    return found;
}

// Ticks until the node asks for votes, and returns that output.
inline Output tick_until_election(Node& node) {
    const Term before = node.term();
    Output output;
    for (int i = 0; i < 100 && node.term() == before; ++i) {
        output = node.tick();
    }
    return output;
}

// Makes a node of 5 win an election with votes from nodes other than itself.
inline Output elect(Node& node, NodeId voter_a, NodeId voter_b, NodeId self) {
    tick_until_election(node);
    node.step({voter_a, self, node.term(), VoteReply{true}});
    return node.step({voter_b, self, node.term(), VoteReply{true}});
}

// Several nodes joined by a perfect network, except for nodes listed in `down`.
// The full simulator with faults arrives in Phase 2.
struct Cluster {
    std::map<NodeId, Node> nodes;
    std::map<NodeId, std::vector<LogEntry>> applied;
    std::map<Term, std::set<NodeId>> leaders_by_term;
    std::set<NodeId> down;
    std::deque<Message> network;

    explicit Cluster(NodeId size) {
        for (NodeId id = 1; id <= size; ++id) {
            nodes.emplace(id, Node(config_for(id, size)));
        }
    }

    void take(NodeId id, const Output& output) {
        network.insert(network.end(), output.messages.begin(), output.messages.end());
        applied[id].insert(applied[id].end(), output.committed.begin(), output.committed.end());
        const Node& node = nodes.at(id);
        if (node.role() == Role::Leader) {
            leaders_by_term[node.term()].insert(id);
        }
    }

    void deliver_all() {
        while (!network.empty()) {
            const Message message = network.front();
            network.pop_front();
            if (!down.contains(message.from) && !down.contains(message.to)) {
                take(message.to, nodes.at(message.to).step(message));
            }
        }
    }

    void tick(int count) {
        for (int i = 0; i < count; ++i) {
            for (auto& [id, node] : nodes) {
                if (!down.contains(id)) {
                    take(id, node.tick());
                }
            }
            deliver_all();
        }
    }

    // The live leader with the highest term, if there is one.
    std::optional<NodeId> leader() const {
        std::optional<NodeId> best;
        for (const auto& [id, node] : nodes) {
            if (!down.contains(id) && node.role() == Role::Leader &&
                (!best || node.term() > nodes.at(*best).term())) {
                best = id;
            }
        }
        return best;
    }
};

}  // namespace raft::test
