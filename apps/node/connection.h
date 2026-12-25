#pragma once

#include <array>
#include <asio.hpp>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "apps/node/protocol.h"

namespace node {

// One TCP connection that sends and receives whole packets.
//
// Asio works with callbacks: async_read returns at once, and calls us back when data
// has arrived. By then the connection might have been dropped, so each callback holds
// a shared_ptr to it. The connection is destroyed when the last callback is done.
class Connection : public std::enable_shared_from_this<Connection> {
  public:
    using OnPacket = std::function<void(const std::shared_ptr<Connection>&, Packet)>;
    using OnClose = std::function<void()>;

    Connection(asio::ip::tcp::socket socket, OnPacket on_packet, OnClose on_close);

    void start();
    void send(const Packet& packet);  // Dropped if closed or if too much is waiting.
    void close();

  private:
    void read_header();
    void read_body(std::size_t size);
    void write_next();

    asio::ip::tcp::socket socket_;
    OnPacket on_packet_;
    OnClose on_close_;
    bool closed_ = false;
    std::array<char, frame_header_size> header_{};
    std::string body_;
    std::deque<std::string> outbox_;  // The first one is being written now.
};

// The length and content of a packet, ready to send.
std::string make_frame(const Packet& packet);
// The length in a header. Empty if it is larger than allowed.
std::optional<std::size_t> frame_size(std::string_view header);

}  // namespace node
