#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "kv/command.h"
#include "raft/random.h"
#include "raft/types.h"

namespace sim {

struct Request {
    raft::NodeId to = 0;
    kv::Command command;
};

struct Response {
    kv::ClientId client = 0;
    kv::RequestId request = 0;
    std::optional<kv::Result> result;    // Empty: "I am not the leader".
    std::optional<raft::NodeId> leader;  // Then, who might be.
};

// A client that sends one request at a time. If no answer comes, it retries with the
// same request number, and after a long wait it gives up without knowing the result.
class Client {
  public:
    enum class Action { Nothing, Start, Retry };

    // An automatic client makes up its own requests, and gives up on slow ones.
    Client(kv::ClientId id, raft::NodeId cluster_size, bool automatic, std::uint64_t retry_interval)
        : id_(id),
          cluster_size_(cluster_size),
          automatic_(automatic),
          retry_interval_(retry_interval) {}

    // Starts a request. If one is still waiting, the client gives up on it.
    void start(kv::Command command);

    // One round passes. Start and Retry mean: send command() to target().
    Action tick(raft::Random& random);

    // The target was not the leader. Try the one it named, or else any node.
    void redirect(std::optional<raft::NodeId> leader, raft::Random& random);
    void finish(const kv::Result& result);

    kv::ClientId id() const { return id_; }
    const kv::Command& command() const { return command_; }
    raft::NodeId target() const { return target_; }
    bool is_waiting_for(kv::RequestId request) const {
        return waiting_ && command_.request == request;
    }

    // Where this client's current request is stored in the recorded history.
    std::size_t history_index() const { return history_index_; }
    void set_history_index(std::size_t index) { history_index_ = index; }

  private:
    kv::Command choose_command(raft::Random& random);

    kv::ClientId id_;
    raft::NodeId cluster_size_;
    bool automatic_;
    std::uint64_t retry_interval_;
    bool waiting_ = false;
    std::uint64_t rounds_waited_ = 0;
    raft::NodeId target_ = 1;
    kv::Command command_;
    std::size_t history_index_ = 0;
    std::map<std::string, std::optional<std::string>> last_seen_;  // Makes some swaps succeed.
};

}  // namespace sim
