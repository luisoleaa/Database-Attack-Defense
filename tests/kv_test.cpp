#include <gtest/gtest.h>

#include <cstddef>
#include <optional>
#include <string>
#include <utility>

#include "kv/command.h"
#include "kv/replica.h"
#include "kv/store.h"

namespace kv {

TEST(Command, SurvivesEncoding) {
    const std::string odd("a\0\xFF\n", 4);
    for (const Command& command : {Command{1, 2, Operation::Get, "k", "", std::nullopt},
                                   Command{~0ULL, 300, Operation::Set, odd, odd, std::nullopt},
                                   Command{3, 4, Operation::Cas, "", "new", ""},
                                   Command{3, 4, Operation::Cas, "k", "new", odd}}) {
        EXPECT_EQ(decode(encode(command)), command);
    }
}

TEST(Command, RejectsMalformedBytes) {
    const std::string good = encode({1, 2, Operation::Cas, "key", "new", "old"});
    for (std::size_t size = 0; size < good.size(); ++size) {
        EXPECT_FALSE(decode(good.substr(0, size)).has_value()) << size;
    }
    EXPECT_FALSE(decode(good + "x").has_value());
    std::string bad_operation = good;
    bad_operation[16] = 9;
    EXPECT_FALSE(decode(bad_operation).has_value());
    std::string huge_length = good;
    huge_length[31] = '\xFF';
    EXPECT_FALSE(decode(huge_length).has_value());
}

// Sends each request with a fresh number, like a client that never retries.
struct StoreTest : testing::Test {
    Store store;
    RequestId next = 1;

    std::optional<Result> run(Operation operation, std::string value = "",
                              std::optional<std::string> expected = std::nullopt) {
        return store.apply({1, next++, operation, "k", std::move(value), std::move(expected)});
    }
};

TEST_F(StoreTest, GetSetDelete) {
    EXPECT_EQ(run(Operation::Get), (Result{false, std::nullopt}));
    EXPECT_EQ(run(Operation::Set, "a"), (Result{true, std::nullopt}));
    EXPECT_EQ(run(Operation::Get), (Result{true, "a"}));
    EXPECT_EQ(run(Operation::Delete), (Result{true, std::nullopt}));
    EXPECT_EQ(run(Operation::Delete), (Result{false, std::nullopt}));
    EXPECT_EQ(run(Operation::Get), (Result{false, std::nullopt}));
}

TEST_F(StoreTest, CompareAndSwap) {
    EXPECT_FALSE(run(Operation::Cas, "a", "wrong")->ok);
    EXPECT_TRUE(run(Operation::Cas, "a", std::nullopt)->ok);  // Only if absent.
    EXPECT_FALSE(run(Operation::Cas, "b", std::nullopt)->ok);
    EXPECT_FALSE(run(Operation::Cas, "b", "wrong")->ok);
    EXPECT_TRUE(run(Operation::Cas, "b", "a")->ok);
    EXPECT_EQ(run(Operation::Get)->value, "b");
}

TEST(Store, RetryIsAppliedOnceAndGetsTheOriginalResult) {
    Store store;
    const Command remove{1, 2, Operation::Delete, "k", "", std::nullopt};
    store.apply({1, 1, Operation::Set, "k", "a", std::nullopt});
    EXPECT_TRUE(store.apply(remove)->ok);
    store.apply({2, 1, Operation::Set, "k", "b", std::nullopt});
    EXPECT_TRUE(store.apply(remove)->ok);  // Same answer, but "b" must survive.
    EXPECT_EQ(store.data().at("k"), "b");
    // An older request of client 1 turns up late.
    EXPECT_FALSE(store.apply({1, 1, Operation::Set, "k", "a", std::nullopt}).has_value());
    EXPECT_EQ(store.data().at("k"), "b");
}

TEST(Replica, AnswersOnlyWaitingClientsAndOnlyOnce) {
    Replica replica;
    const std::string bytes = encode({7, 1, Operation::Set, "k", "a", std::nullopt});
    const raft::LogEntry entry{1, 2, raft::EntryKind::Command, bytes};
    EXPECT_FALSE(replica.apply({1, 1, raft::EntryKind::NoOp, ""}).has_value());
    replica.wait_for(7, 1);
    const std::optional<Reply> reply = replica.apply(entry);
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->client, 7U);
    EXPECT_TRUE(reply->result.ok);
    EXPECT_FALSE(replica.apply(entry).has_value());
}

}  // namespace kv
