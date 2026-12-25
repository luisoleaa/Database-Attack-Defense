#pragma once

#include <asio.hpp>
#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "apps/node/protocol.h"
#include "kv/command.h"

namespace node {

// Sends one request at a time and waits for the answer. Each thread needs its own.
class Client {
  public:
    // The ID must be different for every client that ever talks to the cluster.
    Client(const std::vector<Address>& addresses, kv::ClientId id);

    // Finds the leader and retries as needed, always with the same request number, so
    // the command is applied at most once. Empty means there was no answer in time:
    // the command may have happened, may still happen, or may never happen.
    std::optional<kv::Result> run(kv::Command command, std::chrono::milliseconds timeout);

  private:
    using Clock = std::chrono::steady_clock;

    std::optional<Response> try_once(const kv::Command& command, Clock::time_point deadline);
    bool connect(Clock::time_point deadline);
    std::optional<Packet> receive(Clock::time_point deadline);
    // Runs the operation just started. If time runs out, closes the socket.
    bool finish_by(Clock::time_point deadline, const asio::error_code& result);

    asio::io_context io_;
    std::vector<asio::ip::tcp::resolver::results_type> nodes_;
    kv::ClientId id_;
    kv::RequestId last_request_ = 0;
    std::size_t target_ = 0;
    asio::ip::tcp::socket socket_;
};

}  // namespace node
