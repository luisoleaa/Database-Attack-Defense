#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <stdexcept>

#include "raft_helpers.h"

namespace raft::test {

Message append(NodeId from, NodeId to, Term term, AppendRequest request) {
    return {from, to, term, std::move(request)};
}

Message matched(NodeId from, Term term, Index index) {
    return {from, 1, term, AppendReply{true, index, 0}};
}

TEST(Replication, NewLeaderAppendsAnEmptyEntry) {
    Node node(config_for(1));
    const Output output = elect(node, 2, 3, 1);
    ASSERT_TRUE(output.log_change.has_value());  // Must be saved before it is sent.
    EXPECT_EQ(output.log_change->entries, (std::vector<LogEntry>{{1, 1, EntryKind::NoOp, ""}}));
    EXPECT_EQ(bodies<AppendRequest>(output).at(0).entries, output.log_change->entries);
}

TEST(Replication, OnlyTheLeaderAcceptsCommands) {
    Node node(config_for(1));
    EXPECT_EQ(node.propose("a").index, std::nullopt);
    EXPECT_EQ(node.log().last_index(), 0U);
    elect(node, 2, 3, 1);
    const ProposeResult result = node.propose("a");
    EXPECT_EQ(result.index, 2U);
    ASSERT_TRUE(result.output.log_change.has_value());
    EXPECT_EQ(result.output.log_change->entries.at(0).command, "a");
}

TEST(Replication, CommitsWithThreeOfFiveButNotTwo) {
    Node node(config_for(1));
    elect(node, 2, 3, 1);
    node.propose("a");
    Output output = node.step(matched(2, 1, 2));
    output = node.step(matched(2, 1, 2));  // A duplicate reply is not a third copy.
    EXPECT_EQ(node.commit_index(), 0U);
    EXPECT_TRUE(output.committed.empty());
    output = node.step(matched(3, 1, 2));
    EXPECT_EQ(node.commit_index(), 2U);
    ASSERT_EQ(output.committed.size(), 2U);
    EXPECT_EQ(output.committed.at(1).command, "a");
    output = node.step(matched(4, 1, 2));
    EXPECT_TRUE(output.committed.empty());  // Never handed out twice.
}

TEST(Replication, AppliesOnceAndInOrderEverywhere) {
    Cluster cluster(5);
    cluster.tick(50);
    ASSERT_TRUE(cluster.leader().has_value());
    const NodeId leader = *cluster.leader();
    for (int i = 0; i < 20; ++i) {
        cluster.take(leader, cluster.nodes.at(leader).propose(std::to_string(i)).output);
    }
    cluster.tick(10);
    for (const auto& [id, applied] : cluster.applied) {
        ASSERT_EQ(applied.size(), 21U) << "node " << id;
        for (std::size_t i = 0; i < applied.size(); ++i) {
            EXPECT_EQ(applied[i].index, i + 1);
            EXPECT_EQ(applied[i].command, i == 0 ? "" : std::to_string(i - 1));
        }
    }
}

// Section 5.3, Figure 7: followers can be missing entries, have extra ones, or both.
TEST(Replication, RepairsDivergedFollowers) {
    const std::vector<LogEntry> leader_log = {entry(1, 1), entry(1, 2), entry(4, 3), entry(5, 4),
                                              entry(6, 5)};
    const std::vector<std::vector<LogEntry>> follower_logs = {
        {},
        {entry(1, 1), entry(1, 2)},
        {entry(1, 1), entry(1, 2), entry(4, 3), entry(5, 4), entry(6, 5), entry(6, 6, "extra")},
        {entry(1, 1), entry(2, 2, "bad"), entry(3, 3, "bad"), entry(3, 4, "bad"),
         entry(3, 5, "bad"), entry(3, 6, "bad"), entry(3, 7, "bad")},
    };
    for (const std::vector<LogEntry>& follower_log : follower_logs) {
        Node leader(config_for(1), HardState{6, std::nullopt}, leader_log);
        Node follower(config_for(2), HardState{6, std::nullopt}, follower_log);
        std::vector<LogEntry> disk = follower_log;  // Follows log_change, like real storage.

        std::deque<Message> network;
        const auto send_all = [&](const Output& output) {
            for (const Message& message : output.messages) {
                if (message.to <= 2) {
                    network.push_back(message);
                }
            }
        };
        send_all(elect(leader, 3, 4, 1));
        while (!network.empty()) {
            const Message message = network.front();
            network.pop_front();
            const Output output = message.to == 1 ? leader.step(message) : follower.step(message);
            if (message.to == 2 && output.log_change) {
                disk.resize(output.log_change->from_index - 1);
                disk.insert(disk.end(), output.log_change->entries.begin(),
                            output.log_change->entries.end());
            }
            send_all(output);
        }
        const std::vector<LogEntry> expected = leader.log().slice(1, 6);
        EXPECT_EQ(follower.log().last_index(), 6U);
        EXPECT_EQ(follower.log().slice(1, 6), expected);
        EXPECT_EQ(disk, expected);
    }
}

TEST(Replication, LateOrDuplicateAppendNeverCutsMatchingEntries) {
    Node node(config_for(1));
    const std::vector<LogEntry> all = {entry(1, 1), entry(1, 2), entry(1, 3)};
    node.step(append(2, 1, 1, {0, 0, all, 0}));
    // An older, shorter request arrives afterwards.
    Output output = node.step(append(2, 1, 1, {0, 0, {entry(1, 1)}, 0}));
    EXPECT_EQ(node.log().slice(1, 3), all);
    EXPECT_FALSE(output.log_change.has_value());
    EXPECT_EQ(bodies<AppendReply>(output).at(0).match_index, 1U);  // Claims only what it proved.
    output = node.step(append(2, 1, 1, {0, 0, all, 0}));
    EXPECT_FALSE(output.log_change.has_value());
    EXPECT_EQ(node.log().last_index(), 3U);
}

TEST(Replication, RefusesAGapOrMismatch) {
    Node node(config_for(1), HardState{2, std::nullopt}, {entry(1, 1)});
    Output output = node.step(append(2, 1, 2, {5, 2, {entry(2, 6)}, 0}));
    EXPECT_FALSE(bodies<AppendReply>(output).at(0).success);
    EXPECT_EQ(bodies<AppendReply>(output).at(0).rejected_index, 5U);
    output = node.step(append(2, 1, 2, {1, 2, {entry(2, 2)}, 0}));
    EXPECT_FALSE(bodies<AppendReply>(output).at(0).success);
    EXPECT_EQ(node.log().last_index(), 1U);
}

// Section 5.4.2, Figure 8.
TEST(Replication, OldTermEntryIsNotCommittedByCountingCopies) {
    Node node(config_for(1), HardState{3, std::nullopt}, {entry(1, 1), entry(2, 2)});
    elect(node, 2, 3, 1);  // Leads term 4. Its empty entry is at index 3.
    node.step(matched(2, 4, 2));
    node.step(matched(3, 4, 2));
    node.step(matched(4, 4, 2));
    EXPECT_EQ(node.commit_index(), 0U);  // On four of five nodes, yet not committed.
    node.step(matched(2, 4, 3));
    const Output output = node.step(matched(3, 4, 3));
    EXPECT_EQ(node.commit_index(), 3U);  // The term 4 entry brings the older ones along.
    EXPECT_EQ(output.committed.size(), 3U);
}

TEST(Replication, FollowerCommitsOnlyWhatIsConfirmedToMatch) {
    // Entries 2 and 3 are leftovers from an old leader.
    Node node(config_for(1), HardState{2, std::nullopt}, {entry(1, 1), entry(1, 2), entry(1, 3)});
    Output output = node.step(append(2, 1, 2, {1, 1, {}, 3}));
    EXPECT_EQ(node.commit_index(), 1U);
    EXPECT_EQ(output.committed.size(), 1U);
    output = node.step(append(2, 1, 2, {1, 1, {entry(2, 2)}, 1}));
    EXPECT_EQ(node.commit_index(), 1U);  // Held back by the leader's own commit index.
}

TEST(Replication, LeaderIgnoresLateReplies) {
    Node node(config_for(1), HardState{1, std::nullopt}, {entry(1, 1), entry(1, 2)});
    elect(node, 2, 3, 1);  // Leads term 2, and guesses next_index is 3 for everyone.
    const auto refuse = [&](Term term, Index index) {
        return node.step({2, 1, term, AppendReply{false, 0, index}});
    };
    EXPECT_TRUE(refuse(1, 2).messages.empty());                           // An earlier term.
    EXPECT_EQ(bodies<AppendRequest>(refuse(2, 2)).at(0).prev_index, 1U);  // Steps back once.
    EXPECT_TRUE(refuse(2, 2).messages.empty());                           // A duplicate.

    node.step(matched(2, 2, 3));
    node.step(matched(2, 2, 1));  // An older success arrives late.
    node.step(matched(3, 2, 3));
    EXPECT_EQ(node.commit_index(), 3U);          // Node 2 still counts for index 3.
    EXPECT_TRUE(refuse(2, 3).messages.empty());  // Never steps below what is known to match.
}

TEST(Replication, SendsLongLogsInLimitedBatches) {
    Config config = config_for(1);
    config.max_entries_per_append = 2;
    config.max_appends_at_once = 3;
    std::vector<LogEntry> log;
    for (Index index = 1; index <= 9; ++index) {
        log.push_back(entry(1, index));
    }
    Node node(config, HardState{1, std::nullopt}, log);
    elect(node, 3, 4, 1);  // Its empty entry is at index 10.

    // The indexes in each message sent in reply to an input.
    using Batches = std::vector<std::vector<Index>>;
    const auto batches = [](const Output& output) {
        Batches found;
        for (const AppendRequest& request : bodies<AppendRequest>(output)) {
            found.emplace_back();
            for (const LogEntry& sent : request.entries) {
                found.back().push_back(sent.index);
            }
        }
        return found;
    };
    // Node 2 has an empty log. While searching for a match, send one message at a time.
    for (Index index = 9; index > 1; --index) {
        const Output output = node.step({2, 1, 2, AppendReply{false, 0, index}});
        EXPECT_EQ(batches(output), (Batches{{index, index + 1}}));
    }
    node.step({2, 1, 2, AppendReply{false, 0, 1}});
    // Once a match is known, send several.
    EXPECT_EQ(batches(node.step(matched(2, 2, 2))), (Batches{{3, 4}, {5, 6}, {7, 8}}));
    EXPECT_EQ(batches(node.step(matched(2, 2, 2))), Batches{});  // A duplicate reply.
    EXPECT_EQ(batches(node.step(matched(2, 2, 6))), (Batches{{7, 8}, {9, 10}}));
    EXPECT_EQ(batches(node.step(matched(2, 2, 10))), Batches{});  // Caught up.
}

TEST(Replication, NewLeaderKeepsCommittedEntriesAfterACrash) {
    Cluster cluster(5);
    cluster.tick(50);
    ASSERT_TRUE(cluster.leader().has_value());
    const NodeId first = *cluster.leader();
    cluster.take(first, cluster.nodes.at(first).propose("keep me").output);
    cluster.deliver_all();
    cluster.down.insert(first);
    cluster.tick(100);
    ASSERT_TRUE(cluster.leader().has_value());
    EXPECT_NE(*cluster.leader(), first);
    for (const auto& [id, applied] : cluster.applied) {
        ASSERT_GE(applied.size(), 2U) << "node " << id;
        EXPECT_EQ(applied[1].command, "keep me");
    }
}

TEST(Replication, NothingCommitsWithThreeOfFiveDown) {
    Cluster cluster(5);
    cluster.tick(50);
    ASSERT_TRUE(cluster.leader().has_value());
    const NodeId leader = *cluster.leader();
    const Index before = cluster.nodes.at(leader).commit_index();
    for (NodeId id = 1; cluster.down.size() < 3; ++id) {
        if (id != leader) {
            cluster.down.insert(id);
        }
    }
    cluster.take(leader, cluster.nodes.at(leader).propose("a").output);
    cluster.tick(200);
    EXPECT_EQ(cluster.nodes.at(leader).commit_index(), before);

    cluster.down.erase(cluster.down.begin());  // A third node returns.
    cluster.tick(100);
    ASSERT_TRUE(cluster.leader().has_value());
    EXPECT_GT(cluster.nodes.at(*cluster.leader()).commit_index(), before);
}

// A correct leader never sends these. Believing one would mean confirming entries we do
// not have, or saving a log that cannot be loaded again, so the node must stop instead.
TEST(Replication, StopsOnEntriesThatDoNotFollowEachOther) {
    const std::vector<LogEntry> saved = {entry(1, 1), entry(1, 2), entry(1, 3)};
    const std::vector<std::vector<LogEntry>> malformed = {
        {entry(1, 1)},               // Already present, so nothing would seem wrong.
        {entry(2, 2)},               // Would delete entries.
        {entry(2, 4), entry(2, 6)},  // Would save a log with a gap.
    };
    for (const std::vector<LogEntry>& entries : malformed) {
        Node node(config_for(1), HardState{2, std::nullopt}, saved);
        EXPECT_THROW(node.step(append(2, 1, 2, {3, 1, entries, 0})), std::logic_error);
    }
}

TEST(Replication, StopsOnAReplyThatClaimsMoreThanTheLeaderHas) {
    for (const Index claimed : {Index{2}, std::numeric_limits<Index>::max()}) {
        Node node(config_for(1));
        elect(node, 2, 3, 1);
        EXPECT_THROW(node.step(matched(2, 1, claimed)), std::logic_error);
    }
}

TEST(Replication, AHugeEntryLimitMeansNoLimit) {
    Config config = config_for(1);
    config.max_entries_per_append = std::numeric_limits<std::uint64_t>::max();
    Node node(config);
    elect(node, 2, 3, 1);
    node.step(matched(2, 1, 1));
    const Output output = node.propose("a").output;
    EXPECT_EQ(bodies<AppendRequest>(output).at(0).entries,
              (std::vector<LogEntry>{entry(1, 2, "a")}));
}

TEST(Replication, SingleNodeCommitsAlone) {
    Node node(config_for(1, 1));
    tick_until_election(node);
    const ProposeResult result = node.propose("a");
    ASSERT_EQ(result.output.committed.size(), 1U);
    EXPECT_EQ(result.output.committed.at(0).command, "a");
}

}  // namespace raft::test
