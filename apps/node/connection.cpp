#include "apps/node/connection.h"

#include <cstdint>
#include <optional>
#include <utility>

#include "wire/bytes.h"

namespace node {

namespace {

// Raft copes with lost messages, so dropping some is better than using up all memory
// on a peer that has stopped reading.
constexpr std::size_t max_waiting = 1000;

}  // namespace

std::string make_frame(const Packet& packet) {
    wire::Writer out;
    out.text(encode_packet(packet));  // text() writes the length first.
    return out.take();
}

std::optional<std::size_t> frame_size(std::string_view header) {
    wire::Reader in(header);
    const std::uint64_t size = in.number_up_to(max_frame_size);
    return in.finished() ? std::optional(static_cast<std::size_t>(size)) : std::nullopt;
}

Connection::Connection(asio::ip::tcp::socket socket, OnPacket on_packet, OnClose on_close)
    : socket_(std::move(socket)),
      on_packet_(std::move(on_packet)),
      on_close_(std::move(on_close)) {}

void Connection::start() {
    // Send small packets at once instead of waiting to fill a larger one.
    asio::error_code ignored;
    socket_.set_option(asio::ip::tcp::no_delay(true), ignored);
    read_header();
}

void Connection::send(const Packet& packet) {
    if (closed_ || outbox_.size() >= max_waiting) {
        return;
    }
    outbox_.push_back(make_frame(packet));
    if (outbox_.size() == 1) {
        write_next();
    }
}

void Connection::close() {
    if (closed_) {
        return;
    }
    closed_ = true;
    asio::error_code ignored;
    socket_.close(ignored);
    on_close_();
}

void Connection::read_header() {
    asio::async_read(socket_, asio::buffer(header_),
                     [this, self = shared_from_this()](asio::error_code error, std::size_t) {
                         const auto size = frame_size({header_.data(), header_.size()});
                         if (error || !size) {
                             close();
                             return;
                         }
                         read_body(*size);
                     });
}

void Connection::read_body(std::size_t size) {
    body_.resize(size);
    asio::async_read(socket_, asio::buffer(body_),
                     [this, self = shared_from_this()](asio::error_code error, std::size_t) {
                         std::optional<Packet> packet;
                         if (!error) {
                             packet = decode_packet(body_);
                         }
                         if (!packet) {
                             close();
                             return;
                         }
                         on_packet_(self, std::move(*packet));
                         if (!closed_) {
                             read_header();
                         }
                     });
}

void Connection::write_next() {
    asio::async_write(socket_, asio::buffer(outbox_.front()),
                      [this, self = shared_from_this()](asio::error_code error, std::size_t) {
                          if (error) {
                              close();
                              return;
                          }
                          outbox_.pop_front();
                          if (!outbox_.empty()) {
                              write_next();
                          }
                      });
}

}  // namespace node
