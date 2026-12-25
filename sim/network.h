#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include "raft/types.h"

namespace sim {

// Holds things that arrive later. They come out by arrival time, then in the order
// they were added, so ties never depend on chance.
template <typename T>
class DelayQueue {
  public:
    void add(T item, std::uint64_t arrives_at) {
        items_.emplace(std::pair{arrives_at, next_sequence_}, std::move(item));
        ++next_sequence_;
    }

    // The next item due by `now`, if any.
    std::optional<T> take_due(std::uint64_t now) {
        if (items_.empty() || items_.begin()->first.first > now) {
            return std::nullopt;
        }
        // extract() removes the item from the map and lets us move its contents out.
        return std::move(items_.extract(items_.begin()).mapped());
    }

    // Everything still waiting, as {{arrival time, sequence}, item} pairs.
    const auto& items() const { return items_; }

  private:
    std::map<std::pair<std::uint64_t, std::uint64_t>, T> items_;
    std::uint64_t next_sequence_ = 0;
};

struct Flight {
    raft::Message message;
    std::uint64_t sent_at = 0;
};

// Messages in flight, plus which nodes can currently reach each other.
class Network {
  public:
    void send(raft::Message message, std::uint64_t now, std::uint64_t deliver_at) {
        in_flight_.add({std::move(message), now}, deliver_at);
    }
    std::optional<Flight> take_due(std::uint64_t now) { return in_flight_.take_due(now); }
    const DelayQueue<Flight>& in_flight() const { return in_flight_; }

    // Nodes in `group` can only talk to each other, and so can the rest.
    void partition(std::set<raft::NodeId> group) { group_ = std::move(group); }
    void heal() { group_.clear(); }
    bool connected(raft::NodeId a, raft::NodeId b) const {
        return group_.contains(a) == group_.contains(b);
    }

  private:
    DelayQueue<Flight> in_flight_;
    std::set<raft::NodeId> group_;
};

}  // namespace sim
