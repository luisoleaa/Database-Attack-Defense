#include "sim/invariants.h"

#include <gtest/gtest.h>

#include <optional>
#include <stdexcept>
#include <vector>

#include "raft_helpers.h"

// A checker that accepts everything is worse than none, so every rule here must
// reject a hand-made violation and accept a similar legal case.
namespace sim {

using raft::HardState;
using raft::LogChange;
using raft::LogEntry;
using raft::NodeId;
using raft::test::entry;

void put_log(Disk& disk, const std::vector<LogEntry>& log) {
    disk.write(std::nullopt, LogChange{1, log});
    disk.sync();
}

struct InvariantsTest : testing::Test {
    Invariants::Disks disks;
    Invariants invariants{disks};

    InvariantsTest() {
        for (NodeId id = 1; id <= 5; ++id) {
            disks[id];
        }
    }

    // Puts one entry on nodes 1 to 3 and commits it in term 1.
    void commit_one() {
        for (NodeId id = 1; id <= 3; ++id) {
            put_log(disks.at(id), {entry(1, 1)});
        }
        invariants.applied(1, entry(1, 1), 1);
    }
};

TEST(Disk, CrashLosesOnlyUnsyncedWrites) {
    Disk disk;
    disk.write(HardState{1, 2}, LogChange{1, {entry(1, 1), entry(1, 2)}});
    disk.sync();
    disk.write(HardState{2, std::nullopt}, LogChange{2, {entry(2, 2)}});
    disk.crash();
    disk.sync();
    EXPECT_EQ(disk.state(), (HardState{1, 2}));
    EXPECT_EQ(disk.log(), (std::vector<LogEntry>{entry(1, 1), entry(1, 2)}));
    disk.write(std::nullopt, LogChange{2, {entry(2, 2)}});
    disk.sync();
    EXPECT_EQ(disk.log(), (std::vector<LogEntry>{entry(1, 1), entry(2, 2)}));
}

TEST_F(InvariantsTest, TermsAndVotes) {
    EXPECT_NO_THROW(invariants.state_saved({1, std::nullopt}, {1, 2}));
    EXPECT_NO_THROW(invariants.state_saved({1, 2}, {2, std::nullopt}));
    EXPECT_THROW(invariants.state_saved({2, 1}, {1, 1}), std::logic_error);
    EXPECT_THROW(invariants.state_saved({1, 2}, {1, 3}), std::logic_error);
    EXPECT_THROW(invariants.state_saved({1, 2}, {1, std::nullopt}), std::logic_error);
}

TEST_F(InvariantsTest, OneLeaderPerTerm) {
    EXPECT_TRUE(invariants.leader_seen(1, 1));
    EXPECT_FALSE(invariants.leader_seen(1, 1));
    EXPECT_TRUE(invariants.leader_seen(2, 2));
    EXPECT_THROW(invariants.leader_seen(3, 2), std::logic_error);
}

TEST_F(InvariantsTest, LogMatching) {
    put_log(disks.at(1), {entry(1, 1), entry(2, 2)});
    put_log(disks.at(2), {entry(1, 1), entry(3, 2)});
    EXPECT_NO_THROW(invariants.log_saved(2, 1));  // Different terms may hold different entries.
    put_log(disks.at(2), {entry(1, 1), entry(2, 2, "other")});
    EXPECT_THROW(invariants.log_saved(2, 1), std::logic_error);
    put_log(disks.at(2), {entry(2, 1), entry(2, 2)});  // Same entry 2, different entry 1.
    EXPECT_THROW(invariants.log_saved(2, 1), std::logic_error);
}

TEST_F(InvariantsTest, CommittedEntriesStayOnAMajority) {
    commit_one();
    put_log(disks.at(4), {entry(1, 1)});
    EXPECT_NO_THROW(invariants.log_saved(4, 1));
    put_log(disks.at(1), {});
    EXPECT_NO_THROW(invariants.log_saved(1, 1));  // Three copies are left.
    put_log(disks.at(2), {});
    EXPECT_THROW(invariants.log_saved(2, 1), std::logic_error);
}

TEST_F(InvariantsTest, CommitNeedsAMajority) {
    put_log(disks.at(1), {entry(1, 1)});
    put_log(disks.at(2), {entry(1, 1)});
    EXPECT_THROW(invariants.applied(1, entry(1, 1), 1), std::logic_error);
}

TEST_F(InvariantsTest, NewLeaderHasCommittedEntries) {
    commit_one();
    EXPECT_NO_THROW(invariants.leader_seen(5, 1));  // Not a later term.
    EXPECT_NO_THROW(invariants.leader_seen(3, 2));
    EXPECT_THROW(invariants.leader_seen(4, 3), std::logic_error);
}

TEST_F(InvariantsTest, LeaderCommitsThroughItsOwnTerm) {
    EXPECT_NO_THROW(invariants.leader_committed(entry(3, 9), 3));
    EXPECT_THROW(invariants.leader_committed(entry(2, 9), 3), std::logic_error);
}

TEST_F(InvariantsTest, NodesApplyTheSameEntriesInOrder) {
    commit_one();
    EXPECT_NO_THROW(invariants.applied(2, entry(1, 1), 1));
    EXPECT_THROW(invariants.applied(3, entry(1, 1, "other"), 1), std::logic_error);
    EXPECT_THROW(invariants.applied(4, entry(1, 2), 1), std::logic_error);  // Skipped index 1.
    EXPECT_THROW(invariants.applied(2, entry(1, 1), 1), std::logic_error);  // Applied twice.
    invariants.restarted(2);
    EXPECT_NO_THROW(invariants.applied(2, entry(1, 1), 1));
}

}  // namespace sim
