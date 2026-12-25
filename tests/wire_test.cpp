#include <gtest/gtest.h>

#include <cstddef>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "raft_helpers.h"
#include "wire/bytes.h"
#include "wire/raft_codec.h"

namespace wire {

using raft::test::entry;

TEST(Checksum, MatchesTheStandardTestValue) { EXPECT_EQ(checksum("123456789"), 0xCBF43926U); }

TEST(RaftCodec, SurvivesTheTripAndRejectsEveryTruncation) {
    const std::vector<raft::Message> messages = {
        {1, 2, 3, raft::VoteRequest{4, 5}},
        {1, 2, 3, raft::VoteReply{true}},
        {5, 1, ~0ULL, raft::AppendRequest{6, 7, {entry(1, 7, "a"), entry(2, 8, "")}, 9}},
        {5, 1, 3, raft::AppendRequest{6, 7, {{3, 7, raft::EntryKind::NoOp, ""}}, 9}},
        {1, 2, 3, raft::AppendReply{true, 8, 0}},
        {1, 2, 3, raft::AppendReply{false, 0, 8}},
    };
    for (const raft::Message& message : messages) {
        const std::string bytes = encode(message);
        const std::optional<raft::Message> decoded = decode_message(bytes);
        ASSERT_TRUE(decoded.has_value());
        EXPECT_EQ(decoded->from, message.from);
        EXPECT_EQ(decoded->to, message.to);
        EXPECT_EQ(decoded->term, message.term);
        EXPECT_EQ(decoded->body.index(), message.body.index());
        EXPECT_EQ(encode(*decoded), bytes);  // Covers the fields inside the body.
        for (std::size_t size = 0; size < bytes.size(); ++size) {
            EXPECT_FALSE(decode_message(bytes.substr(0, size)).has_value());
        }
        EXPECT_FALSE(decode_message(bytes + "x").has_value());
    }
    const auto append = std::get<raft::AppendRequest>(decode_message(encode(messages[2]))->body);
    EXPECT_EQ(append.prev_index, 6U);
    EXPECT_EQ(append.prev_term, 7U);
    EXPECT_EQ(append.entries, (std::vector<raft::LogEntry>{entry(1, 7, "a"), entry(2, 8, "")}));
    EXPECT_EQ(append.leader_commit, 9U);
}

}  // namespace wire
