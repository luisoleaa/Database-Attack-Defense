#include "check/linearizability.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace check {

namespace {

using Value = std::optional<std::string>;  // One key's value. Empty means absent.

struct Step {
    kv::Result result;
    Value after;
};

// What one command must do to one key. Written separately from kv::Store on purpose,
// so that a mistake in the store is not repeated here.
Step run(const kv::Command& command, const Value& before) {
    switch (command.operation) {
        case kv::Operation::Get:
            return {{before.has_value(), before}, before};
        case kv::Operation::Set:
            return {{true, std::nullopt}, command.value};
        case kv::Operation::Delete:
            return {{before.has_value(), std::nullopt}, std::nullopt};
        case kv::Operation::Cas:
            if (before == command.expected) {
                return {{true, std::nullopt}, command.value};
            }
            return {{false, std::nullopt}, before};
    }
    return {{}, before};
}

// Searches for a valid order for one key, one request at a time (Wing and Gong, with
// the remembered states suggested by Lowe).
class KeySearch {
  public:
    explicit KeySearch(std::vector<Observation> requests)
        : requests_(std::move(requests)), placed_(requests_.size(), false) {}

    bool possible() { return search(std::nullopt); }

  private:
    bool search(const Value& value) {
        // The next request must start before every unplaced request has finished.
        // Otherwise one that had already finished would be ordered after it.
        std::uint64_t first_finish = std::numeric_limits<std::uint64_t>::max();
        bool all_finished_placed = true;
        for (std::size_t i = 0; i < requests_.size(); ++i) {
            if (!placed_[i] && requests_[i].finished) {
                all_finished_placed = false;
                first_finish = std::min(first_finish, *requests_[i].finished);
            }
        }
        if (all_finished_placed) {
            return true;  // Requests with unknown results may simply never have happened.
        }
        // The same requests placed with the same value leads to the same outcome.
        if (!visited_.emplace(placed_, value).second) {
            return false;
        }
        for (std::size_t i = 0; i < requests_.size(); ++i) {
            const Observation& request = requests_[i];
            if (placed_[i] || request.started > first_finish) {
                continue;
            }
            const Step step = run(request.command, value);
            if (request.result ? step.result != *request.result : step.after == value) {
                // Wrong result, or an unknown request that would change nothing here.
                // Leaving the latter unplaced keeps more options open.
                continue;
            }
            placed_[i] = true;
            if (search(step.after)) {
                return true;
            }
            placed_[i] = false;
        }
        return false;
    }

    std::vector<Observation> requests_;
    std::vector<bool> placed_;
    std::set<std::pair<std::vector<bool>, Value>> visited_;
};

}  // namespace

std::optional<std::string> find_violation(const std::vector<Observation>& history) {
    std::map<std::string, std::vector<Observation>> by_key;
    for (const Observation& observation : history) {
        by_key[observation.command.key].push_back(observation);
    }
    for (auto& [key, requests] : by_key) {
        if (!KeySearch(std::move(requests)).possible()) {
            return key;
        }
    }
    return std::nullopt;
}

}  // namespace check
