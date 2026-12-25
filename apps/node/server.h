#pragma once

#include <asio.hpp>
#include <chrono>
#include <filesystem>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include "apps/node/connection.h"
#include "apps/node/protocol.h"
#include "kv/replica.h"
#include "raft/node.h"
#include "storage/wal.h"

namespace node {

struct ServerOptions {
    raft::NodeId id = 1;
    std::vector<Address> addresses;  // Of every node, this one included.
    std::filesystem::path directory;
    std::chrono::milliseconds tick{20};
};

// A real node: the same raft::Node as in the simulator, with a real clock, network
// and disk around it.
//
// Everything runs on the one thread that calls io.run(), so nothing here needs a lock.
// Any exception, such as a failed save, leaves io.run() and stops the process. That is
// intended: a node that is unsure what it saved must restart from its file.
class Server {
  public:
    Server(asio::io_context& io, const ServerOptions& options);
    void start();

  private:
    // Our connection to another node, used only for sending. The other node opens its
    // own connection for the opposite direction.
    struct Peer {
        asio::ip::tcp::resolver::results_type endpoints;
        std::unique_ptr<asio::ip::tcp::socket> connecting;
        std::unique_ptr<asio::steady_timer> retry_timer;
        std::shared_ptr<Connection> connection;  // Empty while not connected.
    };

    void accept_next();
    void schedule_tick();
    void connect(raft::NodeId id);
    void connect_later(raft::NodeId id);

    void receive(const std::shared_ptr<Connection>& from, Packet packet);
    void handle(const std::shared_ptr<Connection>& from, const raft::Message& message);
    void handle(const std::shared_ptr<Connection>& from, const Request& request);
    void handle(const std::shared_ptr<Connection>& from, const Response& response);
    void handle_output(const raft::Output& output);

    asio::io_context& io_;
    ServerOptions options_;
    asio::ip::tcp::acceptor acceptor_;
    asio::steady_timer tick_timer_;

    storage::Wal wal_;
    raft::Node raft_;
    kv::Replica replica_;

    std::map<raft::NodeId, Peer> peers_;
    // Where to send each answer. weak_ptr does not keep a closed connection alive.
    std::map<std::pair<kv::ClientId, kv::RequestId>, std::weak_ptr<Connection>> waiting_;
};

}  // namespace node
