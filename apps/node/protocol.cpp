#include "apps/node/protocol.h"

#include <cstdint>
#include <limits>

#include "wire/bytes.h"
#include "wire/raft_codec.h"

namespace node {

namespace {

void write_packet(wire::Writer& out, const raft::Message& message) {
    out.text(wire::encode(message));
}
void write_packet(wire::Writer& out, const Request& request) {
    out.text(kv::encode(request.command));
}
void write_packet(wire::Writer& out, const Response& response) {
    out.number(response.client);
    out.number(response.request);
    out.number(response.result ? 1 : 0);
    if (response.result) {
        out.number(response.result->ok ? 1 : 0);
        out.number(response.result->value ? 1 : 0);
        out.text(response.result->value.value_or(""));
    }
    out.number(response.leader ? 1 : 0);
    out.number(response.leader.value_or(0));
}

Response read_response(wire::Reader& in) {
    Response response;
    response.client = in.number();
    response.request = in.number();
    if (in.number_up_to(1) == 1) {
        kv::Result result;
        result.ok = in.number_up_to(1) == 1;
        const bool has_value = in.number_up_to(1) == 1;
        std::string value = in.text();
        if (has_value) {
            result.value = std::move(value);
        }
        response.result = std::move(result);
    }
    const bool has_leader = in.number_up_to(1) == 1;
    const std::uint64_t leader = in.number_up_to(std::numeric_limits<raft::NodeId>::max());
    if (has_leader) {
        response.leader = static_cast<raft::NodeId>(leader);
    }
    return response;
}

}  // namespace

std::string encode_packet(const Packet& packet) {
    wire::Writer out;
    out.number(packet.index());
    std::visit([&](const auto& content) { write_packet(out, content); }, packet);
    return out.take();
}

std::optional<Packet> decode_packet(std::string_view bytes) {
    wire::Reader in(bytes);
    const std::uint64_t type = in.number_up_to(2);
    if (in.failed()) {
        return std::nullopt;
    }
    if (type == 2) {
        Response response = read_response(in);
        return in.finished() ? std::optional<Packet>(std::move(response)) : std::nullopt;
    }
    const std::string content = in.text();
    if (!in.finished()) {
        return std::nullopt;
    }
    if (type == 0) {
        std::optional<raft::Message> message = wire::decode_message(content);
        return message ? std::optional<Packet>(std::move(*message)) : std::nullopt;
    }
    std::optional<kv::Command> command = kv::decode(content);
    return command ? std::optional<Packet>(Request{std::move(*command)}) : std::nullopt;
}

std::optional<std::vector<Address>> parse_addresses(std::string_view text) {
    std::vector<Address> addresses;
    while (true) {
        const std::size_t comma = text.find(',');
        const std::string_view item = text.substr(0, comma);
        const std::size_t colon = item.rfind(':');
        if (colon == std::string_view::npos || colon == 0 || colon + 1 == item.size()) {
            return std::nullopt;
        }
        addresses.push_back(
            {std::string(item.substr(0, colon)), std::string(item.substr(colon + 1))});
        if (comma == std::string_view::npos) {
            return addresses;
        }
        text.remove_prefix(comma + 1);
    }
}

}  // namespace node
