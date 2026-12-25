#include "raft/random.h"

#include <gtest/gtest.h>

#include <limits>
#include <set>

namespace raft {

TEST(Random, MatchesPublishedSplitMix64Values) {
    Random random(1234567);
    EXPECT_EQ(random.next(), 6457827717110365317U);
    EXPECT_EQ(random.next(), 3203168211198807973U);
    EXPECT_EQ(random.next(), 9817491932198370423U);
}

TEST(Random, RangeIncludesBothEndsAndNothingElse) {
    Random random(1);
    std::set<std::uint64_t> seen;
    for (int i = 0; i < 1000; ++i) {
        seen.insert(random.between(10, 19));
    }
    EXPECT_EQ(seen.size(), 10U);
    EXPECT_EQ(*seen.begin(), 10U);
    EXPECT_EQ(*seen.rbegin(), 19U);
}

TEST(Random, RangeHandlesExtremes) {
    Random random(1);
    EXPECT_EQ(random.between(7, 7), 7U);
    Random same_seed(1);
    random = Random(1);
    EXPECT_EQ(random.between(0, std::numeric_limits<std::uint64_t>::max()), same_seed.next());
}

}  // namespace raft
