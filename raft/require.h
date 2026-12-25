#pragma once

#include <stdexcept>

namespace raft {

// Like assert, but also active in release builds, which the fuzzer uses. It throws,
// so the simulator can report which seed broke the rule.
inline void require(bool condition, const char* rule) {
    if (!condition) {
        throw std::logic_error(rule);
    }
}

}  // namespace raft
