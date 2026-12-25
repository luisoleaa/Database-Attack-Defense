#include "check/linearizability.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "raft/random.h"

namespace check {

using kv::Operation;
using kv::Result;
using History = std::vector<Observation>;

const Result done{true, std::nullopt};
const Result refused{false, std::nullopt};
const Result missing{false, std::nullopt};

Observation seen(std::uint64_t started, std::uint64_t finished, Operation operation,
                 std::string value, Result result, std::string key = "k",
                 std::optional<std::string> expected = std::nullopt) {
    return {{0, 0, operation, std::move(key), std::move(value), std::move(expected)},
            started,
            finished,
            std::move(result)};
}
Observation set(std::uint64_t started, std::uint64_t finished, std::string value) {
    return seen(started, finished, Operation::Set, std::move(value), done);
}
Observation get(std::uint64_t started, std::uint64_t finished, std::string value) {
    return seen(started, finished, Operation::Get, "", Result{true, std::move(value)});
}
Observation get_missing(std::uint64_t started, std::uint64_t finished) {
    return seen(started, finished, Operation::Get, "", missing);
}
Observation cas(std::uint64_t started, std::uint64_t finished, std::string expected,
                std::string value, Result result) {
    return seen(started, finished, Operation::Cas, std::move(value), result, "k",
                std::move(expected));
}
Observation remove(std::uint64_t started, std::uint64_t finished, Result result) {
    return seen(started, finished, Operation::Delete, "", result);
}
Observation unknown(Observation observation) {
    observation.finished.reset();
    observation.result.reset();
    return observation;
}

bool valid(const History& history) { return !find_violation(history).has_value(); }

TEST(Linearizability, AcceptsValidHistories) {
    EXPECT_TRUE(valid({}));
    EXPECT_TRUE(valid({get_missing(1, 2), set(3, 4, "a"), get(5, 6, "a")}));
    // A read during a write may see either value.
    EXPECT_TRUE(valid({set(1, 2, "a"), set(3, 6, "b"), get(4, 5, "a")}));
    EXPECT_TRUE(valid({set(1, 2, "a"), set(3, 6, "b"), get(4, 5, "b")}));
    // Overlapping writes can land in either order.
    EXPECT_TRUE(valid({set(1, 4, "a"), set(2, 3, "b"), get(5, 6, "a")}));
    EXPECT_TRUE(valid({set(1, 4, "a"), set(2, 3, "b"), get(5, 6, "b")}));
    EXPECT_TRUE(valid({set(1, 2, "a"), cas(3, 4, "a", "b", done), cas(5, 6, "a", "c", refused),
                       get(7, 8, "b"), remove(9, 10, done), remove(11, 12, missing)}));
}

TEST(Linearizability, AcceptsAnyFateOfAnUnknownRequest) {
    const Observation lost = unknown(set(3, 0, "b"));
    EXPECT_TRUE(valid({set(1, 2, "a"), lost, get(4, 5, "a")}));                  // Never happened.
    EXPECT_TRUE(valid({set(1, 2, "a"), lost, get(4, 5, "b")}));                  // Happened.
    EXPECT_TRUE(valid({set(1, 2, "a"), lost, get(4, 5, "a"), get(6, 7, "b")}));  // Happened late.
}

TEST(Linearizability, RejectsInvalidHistories) {
    EXPECT_FALSE(valid({get(1, 2, "a")})) << "value from nowhere";
    EXPECT_FALSE(valid({set(1, 2, "a"), get_missing(3, 4)})) << "lost write";
    EXPECT_FALSE(valid({set(1, 2, "a"), set(3, 4, "b"), get(5, 6, "a")})) << "stale read";
    EXPECT_FALSE(valid({set(1, 2, "a"), set(3, 8, "b"), get(4, 5, "b"), get(6, 7, "a")}))
        << "a read went back in time";
    EXPECT_FALSE(valid({set(1, 2, "a"), cas(3, 6, "a", "b", done), cas(4, 5, "a", "c", done)}))
        << "both swaps won";
    EXPECT_FALSE(valid({set(1, 2, "a"), cas(3, 4, "a", "b", refused)})) << "swap wrongly refused";
    EXPECT_FALSE(valid({set(1, 2, "a"), remove(3, 4, missing)})) << "delete missed the key";
    EXPECT_FALSE(valid({set(1, 2, "a"), remove(3, 4, done), get(5, 6, "a")})) << "undeleted";
    EXPECT_FALSE(valid({set(1, 2, "a"), get(3, 4, "a"), set(5, 6, "b"), get(7, 8, "a")}))
        << "a write was applied twice";
}

TEST(Linearizability, RejectsImpossibleFatesOfAnUnknownRequest) {
    EXPECT_FALSE(valid({get(1, 2, "b"), unknown(set(3, 0, "b"))})) << "seen before it was sent";
    EXPECT_FALSE(valid({set(1, 2, "a"), unknown(set(3, 0, "b")), get(4, 5, "b"), get(6, 7, "a")}))
        << "happened, then un-happened";
    EXPECT_FALSE(valid(
        {set(1, 2, "a"), unknown(set(3, 0, "b")), get(4, 5, "b"), set(6, 7, "c"), get(8, 9, "b")}))
        << "happened twice";
}

TEST(Linearizability, ChecksEveryKey) {
    const Observation bad = seen(3, 4, Operation::Get, "", Result{true, "a"}, "other");
    EXPECT_EQ(find_violation({set(1, 2, "a"), get(5, 6, "a"), bad}), "other");
}

// Compares the search with the definition itself: try every subset and every order.
bool valid_by_brute_force(const History& history) {
    std::vector<std::size_t> order(history.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    do {
        for (std::size_t skipped = 0; skipped < (std::size_t{1} << history.size()); ++skipped) {
            std::optional<std::string> value;
            bool fits = true;
            std::uint64_t latest_start = 0;
            for (const std::size_t i : order) {
                const Observation& request = history[i];
                if ((skipped >> i & 1U) != 0) {
                    fits = fits && !request.finished;  // Only unknown requests may be skipped.
                    continue;
                }
                fits = fits && (!request.finished || *request.finished > latest_start);
                latest_start = std::max(latest_start, request.started);
                const kv::Command& command = request.command;
                Result expected{true, std::nullopt};
                if (command.operation == Operation::Get) {
                    expected = {value.has_value(), value};
                } else if (command.operation == Operation::Set) {
                    value = command.value;
                } else if (command.operation == Operation::Delete) {
                    expected.ok = value.has_value();
                    value.reset();
                } else if (value == command.expected) {
                    value = command.value;
                } else {
                    expected.ok = false;
                }
                fits = fits && (!request.result || *request.result == expected);
            }
            if (fits) {
                return true;
            }
        }
    } while (std::next_permutation(order.begin(), order.end()));
    return false;
}

TEST(Linearizability, AgreesWithBruteForceOnRandomHistories) {
    raft::Random random(1);
    int accepted = 0;
    constexpr int rounds = 2000;
    for (int round = 0; round < rounds; ++round) {
        std::vector<std::uint64_t> times(10);
        std::iota(times.begin(), times.end(), std::uint64_t{1});
        for (std::size_t i = times.size() - 1; i > 0; --i) {
            std::swap(times[i], times[static_cast<std::size_t>(random.between(0, i))]);
        }
        const auto letter = [&] { return std::string(1, random.between(0, 1) == 0 ? 'a' : 'b'); };
        History history;
        for (std::size_t i = 0; i < 5; ++i) {
            const auto operation = static_cast<Operation>(random.between(0, 3));
            Result result{operation == Operation::Set || random.between(0, 1) == 1, std::nullopt};
            if (operation == Operation::Get && result.ok) {
                result.value = letter();
            }
            Observation observation =
                seen(std::min(times[2 * i], times[2 * i + 1]),
                     std::max(times[2 * i], times[2 * i + 1]), operation, letter(), result);
            if (random.between(0, 1) == 0) {
                observation.command.expected = letter();
            }
            history.push_back(random.between(0, 4) == 0 ? unknown(observation) : observation);
        }
        const bool expected = valid_by_brute_force(history);
        ASSERT_EQ(valid(history), expected) << "round " << round;
        accepted += expected ? 1 : 0;
    }
    // Both answers must be common, or the comparison would prove little.
    EXPECT_GT(accepted, rounds / 10);
    EXPECT_LT(accepted, rounds * 9 / 10);
}

}  // namespace check
