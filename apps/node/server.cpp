#include "apps/node/server.h"

#include <cstdint>
#include <iostream>
#include <optional>
#include <random>
#include <variant>

namespace node {

namespace {

constexpr std::chrono::milliseconds reconnect_delay{100};

// The port also guards against starting the same node twice, which would let one node
// vote twice. "Reuse address" means different things: on Linux it only allows a quick
// restart, but on Windows it lets two running programs share the port.
#ifdef _WIN32
constexpr bool reuse_address = false;
#else
constexpr bool reuse_address = true;
#endif

raft::Config raft_config(const ServerOptions& options) {
    raft::Config config;
    config.id = options.id;
    for (raft::NodeId id = 1; id <= options.addresses.size(); ++id) {
        if (id != options.id) {
            config.peers.push_back(id);
        }
    }
    // Real servers want real randomness, so that they do not pick the same timeouts.
    std::random_device device;
    config.seed = (std::uint64_t{device()} << 32U) | device();
    return config;
}

asio::ip::tcp::endpoint own_endpoint(asio::io_context& io, const ServerOptions& options) {
    const Address& address = options.addresses.at(options.id - 1);
    asio::ip::tcp::resolver resolver(io);
    return resolver.resolve(address.host, address.port).begin()->endpoint();
}

}  // namespace

Server::Server(asio::io_context& io, const ServerOptions& options)
    : io_(io),
      options_(options),
      acceptor_(io, own_endpoint(io, options), reuse_address),
      tick_timer_(io),
      wal_(options.directory / "wal"),
      raft_(raft_config(options), wal_.recovered_state(), wal_.recovered_log()) {}

void Server::start() {
    std::cout << "node " << options_.id << " started in term " << raft_.term() << " with "
              << raft_.log().last_index() << " log entries" << std::endl;
    asio::ip::tcp::resolver resolver(io_);
    for (raft::NodeId id = 1; id <= options_.addresses.size(); ++id) {
        if (id != options_.id) {
            const Address& address = options_.addresses[id - 1];
            peers_[id].endpoints = resolver.resolve(address.host, address.port);
            connect(id);
        }
    }
    accept_next();
    schedule_tick();
}

void Server::accept_next() {
    acceptor_.async_accept([this](asio::error_code error, asio::ip::tcp::socket socket) {
        if (!error) {
            std::make_shared<Connection>(
                std::move(socket),
                [this](const std::shared_ptr<Connection>& from, Packet packet) {
                    receive(from, std::move(packet));
                },
                [] {})
                ->start();
        }
        accept_next();
    });
}

void Server::schedule_tick() {
    // Counts from now, not from the last deadline. After a slow save, catching up on
    // missed ticks all at once could start an election for no reason.
    tick_timer_.expires_after(options_.tick);
    tick_timer_.async_wait([this](asio::error_code error) {
        if (error) {
            return;
        }
        handle_output(raft_.tick());
        schedule_tick();
    });
}

void Server::connect(raft::NodeId id) {
    Peer& peer = peers_.at(id);
    peer.connecting = std::make_unique<asio::ip::tcp::socket>(io_);
    asio::async_connect(*peer.connecting, peer.endpoints,
                        [this, id](asio::error_code error, const asio::ip::tcp::endpoint&) {
                            Peer& connected = peers_.at(id);
                            if (error) {
                                connect_later(id);
                                return;
                            }
                            connected.connection = std::make_shared<Connection>(
                                std::move(*connected.connecting),
                                [](const std::shared_ptr<Connection>&, const Packet&) {},
                                [this, id] {
                                    peers_.at(id).connection.reset();
                                    connect_later(id);
                                });
                            connected.connection->start();
                        });
}

void Server::connect_later(raft::NodeId id) {
    Peer& peer = peers_.at(id);
    peer.retry_timer = std::make_unique<asio::steady_timer>(io_, reconnect_delay);
    peer.retry_timer->async_wait([this, id](asio::error_code error) {
        if (!error) {
            connect(id);
        }
    });
}

void Server::receive(const std::shared_ptr<Connection>& from, Packet packet) {
    std::visit([&](const auto& content) { handle(from, content); }, packet);
}

void Server::handle(const std::shared_ptr<Connection>& from, const raft::Message& message) {
    if (message.to != options_.id || !peers_.contains(message.from)) {
        std::cerr << "ignoring a message meant for another cluster" << std::endl;
        from->close();
        return;
    }
    handle_output(raft_.step(message));
}

void Server::handle(const std::shared_ptr<Connection>& from, const Request& request) {
    const kv::Command& command = request.command;
    std::string bytes = kv::encode(command);
    if (bytes.size() > max_command_size) {
        from->close();
        return;
    }
    const raft::ProposeResult proposed = raft_.propose(std::move(bytes));
    if (!proposed.index) {
        from->send(Response{command.client, command.request, std::nullopt, raft_.leader()});
        return;
    }
    replica_.wait_for(command.client, command.request);
    waiting_[{command.client, command.request}] = from;
    handle_output(proposed.output);
}

void Server::handle(const std::shared_ptr<Connection>& from, const Response&) {
    from->close();  // Servers never ask anything, so this is not a proper client.
}

// The order here is the promise that raft::Output asks for: save, then send, then apply.
void Server::handle_output(const raft::Output& output) {
    wal_.save(output.hard_state, output.log_change);  // Returns once it is on disk.

    for (const raft::Message& message : output.messages) {
        if (const std::shared_ptr<Connection>& connection = peers_.at(message.to).connection) {
            connection->send(message);
        }
    }

    for (const raft::LogEntry& entry : output.committed) {
        const std::optional<kv::Reply> reply = replica_.apply(entry);
        if (!reply) {
            continue;
        }
        const auto found = waiting_.find({reply->client, reply->request});
        if (found == waiting_.end()) {
            continue;
        }
        // lock() gives a usable pointer, or nothing if the client has gone away.
        if (const std::shared_ptr<Connection> client = found->second.lock()) {
            client->send(Response{reply->client, reply->request, reply->result, std::nullopt});
        }
        waiting_.erase(found);
    }
}

}  // namespace node
