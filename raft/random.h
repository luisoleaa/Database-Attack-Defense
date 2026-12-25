#pragma once

#include <cstdint>

namespace raft {

// A small seeded random generator. The same seed gives the same numbers on every
// platform, which std:: distributions do not promise.
class Random {
  public:
    explicit Random(std::uint64_t seed) : state_(seed) {}

    std::uint64_t next();

    // A number from low to high, including both ends. Every value is equally likely.
    std::uint64_t between(std::uint64_t low, std::uint64_t high);

  private:
    std::uint64_t state_;
};

}  // namespace raft
