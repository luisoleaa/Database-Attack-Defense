#include "sim/client.h"

#include <array>

namespace sim {

namespace {

constexpr std::uint64_t start_chance = 200;  // Out of 1000, per idle round.
constexpr std::uint64_t retry_interval = 20;
constexpr std::uint64_t give_up_after = 120;

// Few keys, so that clients often collide.
constexpr std::array<const char*, 3> keys = {"a", "b", "c"};

}  // namespace

Client::Action Client::tick(raft::Random& random) {
    if (waiting_) {
        ++rounds_waited_;
        if (rounds_waited_ >= give_up_after) {
            waiting_ = false;
        } else if (rounds_waited_ % retry_interval == 0) {
            redirect(std::nullopt, random);
            return Action::Retry;
        }
        return Action::Nothing;
    }
    if (random.between(1, 1000) > start_chance) {
        return Action::Nothing;
    }
    choose_command(random);
    waiting_ = true;
    rounds_waited_ = 0;
    return Action::Start;
}

void Client::redirect(std::optional<raft::NodeId> leader, raft::Random& random) {
    // Not value_or(), which would use up a random number even when it is not needed.
    target_ = leader ? *leader : static_cast<raft::NodeId>(random.between(1, cluster_size_));
}

void Client::finish(const kv::Result& result) {
    waiting_ = false;
    std::optional<std::string>& seen = last_seen_[command_.key];
    if (command_.operation == kv::Operation::Get) {
        seen = result.value;
    } else if (command_.operation == kv::Operation::Delete) {
        seen.reset();
    } else if (result.ok) {
        seen = command_.value;
    }
}

void Client::choose_command(raft::Random& random) {
    ++command_.request;
    command_.client = id_;
    command_.operation = static_cast<kv::Operation>(random.between(0, 3));
    command_.key = keys.at(static_cast<std::size_t>(random.between(0, keys.size() - 1)));
    // Every written value is different, so a read shows exactly which write it saw.
    command_.value = std::to_string(id_) + "-" + std::to_string(command_.request);
    command_.expected.reset();
    if (command_.operation == kv::Operation::Cas) {
        command_.expected = last_seen_[command_.key];
    }
}

}  // namespace sim
