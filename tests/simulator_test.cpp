#include "sim/simulator.h"

#include <gtest/gtest.h>

#include <sstream>

namespace sim {

TEST(Simulator, SameSeedGivesIdenticalTrace) {
    for (std::uint64_t seed = 1; seed <= 5; ++seed) {
        std::ostringstream first;
        std::ostringstream second;
        const RunResult a = run_seed(seed, &first);
        const RunResult b = run_seed(seed, &second);
        EXPECT_FALSE(first.str().empty());
        EXPECT_EQ(first.str(), second.str());
        EXPECT_EQ(a.trace_hash, b.trace_hash);
        EXPECT_EQ(a.trace_hash, run_seed(seed).trace_hash);  // Printing changes nothing.
    }
    EXPECT_NE(run_seed(1).trace_hash, run_seed(2).trace_hash);
}

// The full 10,000 seeds run in the fuzz program. This smaller set also runs under
// the sanitizers.
TEST(Simulator, SeedsPassAndFaultsReallyHappen) {
    Stats total;
    for (std::uint64_t seed = 1; seed <= 200; ++seed) {
        const RunResult result = run_seed(seed);
        EXPECT_FALSE(result.failure.has_value()) << "seed " << seed << ": " << *result.failure;
        EXPECT_GT(result.stats.committed, 0U) << "seed " << seed;
        total.crashes += result.stats.crashes;
        total.partitions += result.stats.partitions;
        total.dropped += result.stats.dropped;
        total.duplicated += result.stats.duplicated;
        total.entries_overwritten += result.stats.entries_overwritten;
    }
    EXPECT_GT(total.crashes, 0U);
    EXPECT_GT(total.partitions, 0U);
    EXPECT_GT(total.dropped, 0U);
    EXPECT_GT(total.duplicated, 0U);
    EXPECT_GT(total.entries_overwritten, 0U);
}

}  // namespace sim
