#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include "raft/types.h"

namespace sim {

// Messages in flight, plus which nodes can currently reach each other.
class Network {
  public:
    void send(raft::Message message, std::uint64_t deliver_at);

    // The next message due by `now`, if any.
    std::optional<raft::Message> take_due(std::uint64_t now);

    // Nodes in `group` can only talk to each other, and so can the rest.
    void partition(std::set<raft::NodeId> group) { group_ = std::move(group); }
    void heal() { group_.clear(); }
    bool connected(raft::NodeId a, raft::NodeId b) const {
        return group_.contains(a) == group_.contains(b);
    }

  private:
    // Ordered by delivery time, then by sending order, so ties never depend on chance.
    std::map<std::pair<std::uint64_t, std::uint64_t>, raft::Message> in_flight_;
    std::uint64_t next_sequence_ = 0;
    std::set<raft::NodeId> group_;
};

}  // namespace sim
