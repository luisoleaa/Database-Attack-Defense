#include "apps/node/protocol.h"

#include <gtest/gtest.h>

#include <asio.hpp>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "apps/node/connection.h"
#include "apps/node/server.h"

namespace node {

TEST(Protocol, PacketsSurviveTheTripAndRejectEveryTruncation) {
    kv::Command command;
    command.client = 7;
    command.request = 8;
    command.operation = kv::Operation::Cas;
    command.key = "k";
    command.value = "new";
    command.expected = "old";
    const std::vector<Packet> packets = {
        raft::Message{1, 2, 3, raft::VoteReply{true}},
        Request{command},
        Response{7, 8, kv::Result{true, "value"}, std::nullopt},
        Response{7, 8, kv::Result{false, std::nullopt}, std::nullopt},
        Response{7, 8, std::nullopt, 3},
        Response{7, 8, std::nullopt, std::nullopt},
    };
    for (const Packet& packet : packets) {
        const std::string bytes = encode_packet(packet);
        const std::optional<Packet> decoded = decode_packet(bytes);
        ASSERT_TRUE(decoded.has_value());
        EXPECT_EQ(decoded->index(), packet.index());
        EXPECT_EQ(encode_packet(*decoded), bytes);
        for (std::size_t size = 0; size < bytes.size(); ++size) {
            EXPECT_FALSE(decode_packet(bytes.substr(0, size)).has_value());
        }
        EXPECT_FALSE(decode_packet(bytes + "x").has_value());
    }
    const auto response = std::get<Response>(*decode_packet(encode_packet(packets[2])));
    ASSERT_TRUE(response.result.has_value());
    EXPECT_TRUE(response.result->ok);
    EXPECT_EQ(response.result->value, "value");
    EXPECT_EQ(std::get<Response>(*decode_packet(encode_packet(packets[4]))).leader, 3U);
}

TEST(Protocol, RefusesAFrameThatIsTooLarge) {
    EXPECT_EQ(frame_size(std::string("\5\0\0\0\0\0\0\0", 8)), 5U);
    EXPECT_FALSE(frame_size(std::string(8, '\xFF')).has_value());
}

TEST(Protocol, ReadsAddresses) {
    const auto addresses = parse_addresses("127.0.0.1:7001,host:80");
    ASSERT_TRUE(addresses.has_value());
    ASSERT_EQ(addresses->size(), 2U);
    EXPECT_EQ(addresses->at(0).host, "127.0.0.1");
    EXPECT_EQ(addresses->at(1).port, "80");
    for (const char* bad : {"", "host", ":80", "host:", "a:1,", "a:1,,b:2"}) {
        EXPECT_FALSE(parse_addresses(bad).has_value()) << bad;
    }
}

// Two processes with one identity could vote twice in the same term.
TEST(Server, ASecondCopyRefusesToStart) {
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / "raft_server_second_copy";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directory(folder);
    {
        asio::io_context io;
        ServerOptions options;
        options.addresses = {{"127.0.0.1", "7951"}};
        options.directory = folder;
        const Server first(io, options);
        EXPECT_THROW(Server(io, options), std::system_error);
    }
    std::filesystem::remove_all(folder);
}

}  // namespace node
