#include "raft/random.h"

#include <limits>

#include "raft/require.h"

namespace raft {

// SplitMix64: step a counter by a fixed odd number, then scramble its bits.
// Unsigned overflow is well defined in C++ (it wraps around).
std::uint64_t Random::next() {
    state_ += 0x9E3779B97F4A7C15U;
    std::uint64_t mixed = state_;
    mixed = (mixed ^ (mixed >> 30U)) * 0xBF58476D1CE4E5B9U;
    mixed = (mixed ^ (mixed >> 27U)) * 0x94D049BB133111EBU;
    return mixed ^ (mixed >> 31U);
}

std::uint64_t Random::between(std::uint64_t low, std::uint64_t high) {
    require(low <= high, "Random::between needs low <= high");
    constexpr std::uint64_t max = std::numeric_limits<std::uint64_t>::max();
    if (low == 0 && high == max) {
        return next();
    }
    const std::uint64_t count = high - low + 1;
    // "next() % count" alone would slightly favor small results, because count
    // rarely divides 2^64 evenly. Throw away numbers from the uneven tail.
    const std::uint64_t limit = max - max % count;
    std::uint64_t value = next();
    while (value >= limit) {
        value = next();
    }
    return low + value % count;
}

}  // namespace raft
