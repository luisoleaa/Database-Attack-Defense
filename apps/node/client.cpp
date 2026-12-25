#include "apps/node/client.h"

#include <algorithm>
#include <array>
#include <thread>
#include <utility>
#include <variant>

#include "apps/node/connection.h"

namespace node {

namespace {

constexpr std::chrono::milliseconds attempt_timeout{500};
constexpr std::chrono::milliseconds retry_pause{20};

}  // namespace

Client::Client(const std::vector<Address>& addresses, kv::ClientId id) : id_(id), socket_(io_) {
    asio::ip::tcp::resolver resolver(io_);
    for (const Address& address : addresses) {
        nodes_.push_back(resolver.resolve(address.host, address.port));
    }
}

std::optional<kv::Result> Client::run(kv::Command command, std::chrono::milliseconds timeout) {
    command.client = id_;
    command.request = ++last_request_;
    const Clock::time_point give_up = Clock::now() + timeout;
    while (Clock::now() < give_up) {
        const std::optional<Response> response =
            try_once(command, std::min(give_up, Clock::now() + attempt_timeout));
        if (response && response->result) {
            return response->result;
        }
        // Not the leader, or no answer. Follow its hint, or else try the next node.
        asio::error_code ignored;
        socket_.close(ignored);
        if (response && response->leader && *response->leader >= 1 &&
            *response->leader <= nodes_.size()) {
            target_ = *response->leader - 1;
        } else {
            target_ = (target_ + 1) % nodes_.size();
            std::this_thread::sleep_for(retry_pause);
        }
    }
    return std::nullopt;
}

std::optional<Response> Client::try_once(const kv::Command& command, Clock::time_point deadline) {
    if (!socket_.is_open() && !connect(deadline)) {
        return std::nullopt;
    }
    const std::string frame = make_frame(Request{command});
    asio::error_code result;
    asio::async_write(socket_, asio::buffer(frame),
                      [&](asio::error_code error, std::size_t) { result = error; });
    if (!finish_by(deadline, result)) {
        return std::nullopt;
    }
    while (const std::optional<Packet> packet = receive(deadline)) {
        const Response* response = std::get_if<Response>(&*packet);
        // An answer to an earlier request may still be on its way. Skip it.
        if (response != nullptr && response->client == id_ &&
            response->request == command.request) {
            return *response;
        }
    }
    return std::nullopt;
}

bool Client::connect(Clock::time_point deadline) {
    asio::error_code result;
    asio::async_connect(
        socket_, nodes_[target_],
        [&](asio::error_code error, const asio::ip::tcp::endpoint&) { result = error; });
    if (!finish_by(deadline, result)) {
        return false;
    }
    asio::error_code ignored;
    socket_.set_option(asio::ip::tcp::no_delay(true), ignored);
    return true;
}

std::optional<Packet> Client::receive(Clock::time_point deadline) {
    std::array<char, frame_header_size> header{};
    asio::error_code result;
    const auto save_result = [&](asio::error_code error, std::size_t) { result = error; };
    asio::async_read(socket_, asio::buffer(header), save_result);
    if (!finish_by(deadline, result)) {
        return std::nullopt;
    }
    const std::optional<std::size_t> size = frame_size({header.data(), header.size()});
    if (!size) {
        return std::nullopt;
    }
    std::string body(*size, '\0');
    asio::async_read(socket_, asio::buffer(body), save_result);
    if (!finish_by(deadline, result)) {
        return std::nullopt;
    }
    return decode_packet(body);
}

bool Client::finish_by(Clock::time_point deadline, const asio::error_code& result) {
    io_.restart();
    io_.run_until(deadline);
    if (!io_.stopped()) {
        // Out of time. Closing cancels the operation, and run() lets its callback finish
        // while the variables it refers to still exist.
        asio::error_code ignored;
        socket_.close(ignored);
        io_.run();
        return false;
    }
    return !result;
}

}  // namespace node
