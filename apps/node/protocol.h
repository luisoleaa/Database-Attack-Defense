#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "kv/command.h"
#include "raft/types.h"

namespace node {

// On the network, every message is its length (8 bytes) followed by that many bytes.
constexpr std::size_t frame_header_size = 8;
constexpr std::size_t max_frame_size = std::size_t{64} << 20U;
constexpr std::size_t max_command_size = std::size_t{64} << 10U;

struct Request {
    kv::Command command;
};

struct Response {
    kv::ClientId client = 0;
    kv::RequestId request = 0;
    std::optional<kv::Result> result;    // Empty: "I am not the leader".
    std::optional<raft::NodeId> leader;  // Then, who might be.
};

using Packet = std::variant<raft::Message, Request, Response>;

std::string encode_packet(const Packet& packet);
std::optional<Packet> decode_packet(std::string_view bytes);  // Empty if malformed.

struct Address {
    std::string host;
    std::string port;
};

// Reads "host:port,host:port,...". The first address belongs to node 1, and so on.
std::optional<std::vector<Address>> parse_addresses(std::string_view text);

}  // namespace node
