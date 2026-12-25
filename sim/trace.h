#pragma once

#include <cstdint>
#include <ostream>
#include <string_view>
#include <utility>
#include <vector>

#include "raft/types.h"

namespace sim {

// Records everything that happens in a run. It always keeps a running hash, so two
// runs can be compared cheaply, and also prints each event if given a stream.
class Trace {
  public:
    // string_view points at text owned by someone else, here string literals.
    using Fields = std::vector<std::pair<std::string_view, std::uint64_t>>;

    explicit Trace(std::ostream* out) : out_(out) {}

    void event(std::uint64_t time, std::string_view what, const Fields& fields);
    void message(std::uint64_t time, std::string_view what, const raft::Message& message);

    std::uint64_t hash() const { return hash_; }

  private:
    void mix(std::uint64_t value);
    void mix(std::string_view text);

    std::ostream* out_;  // Not owned. Null means do not print.
    std::uint64_t hash_ = 0xCBF29CE484222325U;
};

}  // namespace sim
