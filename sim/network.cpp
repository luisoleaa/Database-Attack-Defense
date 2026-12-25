#include "sim/network.h"

namespace sim {

void Network::send(raft::Message message, std::uint64_t deliver_at) {
    in_flight_.emplace(std::pair{deliver_at, next_sequence_}, std::move(message));
    ++next_sequence_;
}

std::optional<raft::Message> Network::take_due(std::uint64_t now) {
    if (in_flight_.empty() || in_flight_.begin()->first.first > now) {
        return std::nullopt;
    }
    // extract() removes the item from the map and lets us move the message out.
    return std::move(in_flight_.extract(in_flight_.begin()).mapped());
}

}  // namespace sim
