#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "kv/command.h"

namespace check {

// One request as its client saw it. Times only need to order events: every start and
// finish in a history must have its own number.
struct Observation {
    kv::Command command;
    std::uint64_t started = 0;
    // Both empty if the client gave up waiting. The request may have happened at any
    // later time, or never. That is not the same as a failure.
    std::optional<std::uint64_t> finished;
    std::optional<kv::Result> result;
};

// Judges a history using only what clients observed. It is linearizable if each
// request can be given a single moment, between its start and finish, so that running
// them in that order against one copy of the data gives exactly the observed results.
//
// Returns empty if it is, or else the name of a key whose history has no such order.
// Every command touches one key, and a history is linearizable exactly when each
// key's part is, so keys are checked separately. That keeps the search small.
std::optional<std::string> find_violation(const std::vector<Observation>& history);

}  // namespace check
