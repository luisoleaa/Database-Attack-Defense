#include <gtest/gtest.h>

#include "raft_helpers.h"

namespace raft::test {

TEST(Election, SilentLeaderCausesElectionWithinTimeoutRange) {
    for (std::uint64_t seed = 0; seed < 50; ++seed) {
        Config config = config_for(1);
        config.seed = seed;
        Node node(config);
        int ticks = 0;
        Output output;
        while (node.role() == Role::Follower && ticks < 100) {
            output = node.tick();
            ++ticks;
        }
        EXPECT_GE(ticks, 10);
        EXPECT_LE(ticks, 19);
        EXPECT_EQ(node.role(), Role::Candidate);
        EXPECT_EQ(node.term(), 1U);
        EXPECT_EQ(output.hard_state, (HardState{1, 1}));  // Its own vote must be saved.
        EXPECT_EQ(bodies<VoteRequest>(output).size(), 4U);
    }
}

TEST(Election, NeedsThreeDifferentVotersOfFive) {
    Node node(config_for(1));
    tick_until_election(node);
    node.step({2, 1, 1, VoteReply{true}});
    node.step({2, 1, 1, VoteReply{true}});  // A duplicate must not count.
    node.step({3, 1, 1, VoteReply{false}});
    EXPECT_EQ(node.role(), Role::Candidate);
    const Output output = node.step({4, 1, 1, VoteReply{true}});
    EXPECT_EQ(node.role(), Role::Leader);
    EXPECT_EQ(node.leader(), 1U);
    EXPECT_EQ(bodies<AppendRequest>(output).size(), 4U);  // Announces itself at once.
}

TEST(Election, SplitVoteLeadsToNewTermAndOneWinner) {
    Cluster cluster(4);
    // Two candidates start together and each gets two of four votes.
    std::map<NodeId, Output> requests;
    requests[1] = tick_until_election(cluster.nodes.at(1));
    requests[2] = tick_until_election(cluster.nodes.at(2));
    const auto deliver = [&](NodeId from, NodeId to) {
        for (const Message& message : requests[from].messages) {
            if (message.to == to) {
                cluster.take(to, cluster.nodes.at(to).step(message));
            }
        }
    };
    deliver(1, 3);
    deliver(2, 4);
    deliver(1, 4);
    deliver(2, 3);
    cluster.deliver_all();
    EXPECT_EQ(cluster.nodes.at(1).role(), Role::Candidate);
    EXPECT_EQ(cluster.nodes.at(2).role(), Role::Candidate);

    cluster.tick(200);
    ASSERT_TRUE(cluster.leader().has_value());
    EXPECT_GT(cluster.nodes.at(*cluster.leader()).term(), 1U);
    for (const auto& [term, leaders] : cluster.leaders_by_term) {
        EXPECT_EQ(leaders.size(), 1U) << "term " << term;
    }
}

TEST(Election, GrantsOneVotePerTerm) {
    Node node(config_for(1));
    Output output = node.step({2, 1, 1, VoteRequest{0, 0}});
    EXPECT_TRUE(bodies<VoteReply>(output).at(0).granted);
    EXPECT_EQ(output.hard_state, (HardState{1, 2}));  // Saved along with the reply.

    output = node.step({3, 1, 1, VoteRequest{0, 0}});
    EXPECT_FALSE(bodies<VoteReply>(output).at(0).granted);

    output = node.step({2, 1, 1, VoteRequest{0, 0}});  // The same candidate asks again.
    EXPECT_TRUE(bodies<VoteReply>(output).at(0).granted);

    output = node.step({3, 1, 2, VoteRequest{0, 0}});  // A new term brings a new vote.
    EXPECT_TRUE(bodies<VoteReply>(output).at(0).granted);
}

TEST(Election, VoteSurvivesRestart) {
    Node before(config_for(1));
    const Output saved = before.step({2, 1, 1, VoteRequest{0, 0}});
    ASSERT_TRUE(saved.hard_state.has_value());

    Node after(config_for(1), *saved.hard_state);
    const Output output = after.step({3, 1, 1, VoteRequest{0, 0}});
    EXPECT_FALSE(bodies<VoteReply>(output).at(0).granted);
}

TEST(Election, RefusesCandidateWithOutdatedLog) {
    const std::vector<LogEntry> log = {entry(1, 1), entry(2, 2)};
    const auto grants = [&](Index last_index, Term last_term) {
        Node node(config_for(1), HardState{2, std::nullopt}, log);
        const Output output = node.step({2, 1, 3, VoteRequest{last_index, last_term}});
        return bodies<VoteReply>(output).at(0).granted;
    };
    EXPECT_FALSE(grants(1, 2));  // Same last term, but shorter.
    EXPECT_FALSE(grants(9, 1));  // Longer, but its last term is older.
    EXPECT_TRUE(grants(2, 2));   // Equal.
    EXPECT_TRUE(grants(3, 2));   // Longer.
    EXPECT_TRUE(grants(1, 3));   // Shorter, but its last term is newer.
}

TEST(Election, HigherTermMakesLeaderStepDown) {
    Node node(config_for(1));
    elect(node, 2, 3, 1);
    ASSERT_EQ(node.role(), Role::Leader);
    const Output output = node.step({4, 1, 7, AppendReply{false, 0, 0}});
    EXPECT_EQ(node.role(), Role::Follower);
    EXPECT_EQ(node.leader(), std::nullopt);
    EXPECT_EQ(output.hard_state, (HardState{7, std::nullopt}));
}

TEST(Election, CandidateFollowsTheWinnerOfItsTerm) {
    Node node(config_for(1));
    tick_until_election(node);
    node.step({2, 1, 1, AppendRequest{}});
    EXPECT_EQ(node.role(), Role::Follower);
    EXPECT_EQ(node.leader(), 2U);
}

TEST(Election, IgnoresOldTerms) {
    Node node(config_for(1), HardState{5, std::nullopt});
    Output output = node.step({2, 1, 4, VoteRequest{9, 4}});
    EXPECT_FALSE(bodies<VoteReply>(output).at(0).granted);
    EXPECT_EQ(output.messages.at(0).term, 5U);  // Tells the sender about the newer term.

    output = node.step({2, 1, 4, AppendRequest{}});
    EXPECT_FALSE(bodies<AppendReply>(output).at(0).success);
    EXPECT_EQ(node.leader(), std::nullopt);

    tick_until_election(node);  // Now a candidate in term 6.
    node.step({2, 1, 5, VoteReply{true}});
    node.step({3, 1, 5, VoteReply{true}});
    EXPECT_EQ(node.role(), Role::Candidate);  // Votes from term 5 do not count.
}

// Ticks up to one before the timeout, gives an input, and reports whether the next
// tick starts an election. If it does not, the input reset the timer.
bool resets_timer(const Message& message) {
    Config config = config_for(1);
    config.election_timeout_min = 10;
    config.election_timeout_max = 10;
    Node node(config, HardState{5, std::nullopt}, {entry(5, 1)});
    for (int i = 0; i < 9; ++i) {
        node.tick();
    }
    node.step(message);
    node.tick();
    return node.role() == Role::Follower;
}

TEST(Election, TimerResetsOnlyWhenAllowed) {
    EXPECT_TRUE(resets_timer({2, 1, 5, VoteRequest{1, 5}}));   // Vote granted.
    EXPECT_TRUE(resets_timer({2, 1, 5, AppendRequest{}}));     // Current leader.
    EXPECT_FALSE(resets_timer({2, 1, 6, VoteRequest{0, 0}}));  // Newer term, vote refused.
    EXPECT_FALSE(resets_timer({2, 1, 4, VoteRequest{1, 5}}));  // Old term.
    EXPECT_FALSE(resets_timer({2, 1, 4, AppendRequest{}}));    // Old leader.
}

TEST(Election, HeartbeatsKeepTheLeaderInPlace) {
    Cluster cluster(5);
    cluster.tick(50);
    ASSERT_TRUE(cluster.leader().has_value());
    const NodeId leader = *cluster.leader();
    const Term term = cluster.nodes.at(leader).term();
    cluster.tick(500);
    EXPECT_EQ(cluster.leader(), leader);
    EXPECT_EQ(cluster.nodes.at(leader).term(), term);
}

TEST(Election, SingleNodeElectsItself) {
    Node node(config_for(1, 1));
    tick_until_election(node);
    EXPECT_EQ(node.role(), Role::Leader);
}

}  // namespace raft::test
