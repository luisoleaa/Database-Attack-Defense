#include "sim/seed_run.h"

#include <stdexcept>

#include "check/linearizability.h"
#include "kv/command.h"
#include "raft/require.h"

namespace sim {

namespace {

constexpr std::uint64_t fault_rounds = 500;
constexpr std::uint64_t recovery_rounds = 1000;
constexpr std::uint64_t settle_rounds = 100;

}  // namespace

void SeedRun::step() {
    if (phase_ == Phase::Done) {
        return;
    }
    try {
        advance();
    } catch (const std::logic_error& error) {
        failure_ = error.what();
        enter(Phase::Done);
    }
}

void SeedRun::advance() {
    const std::string final_command =
        kv::encode({0, 1, kv::Operation::Set, "recovered", "yes", std::nullopt});
    // Offer the final write now and then, because the first leader we ask may be an
    // outdated one.
    if (phase_ == Phase::Recovery && phase_rounds_ % 50 == 0) {
        simulator_.propose(final_command);
    }
    simulator_.round();
    ++rounds_;
    ++phase_rounds_;

    if (phase_ == Phase::Faults && phase_rounds_ == fault_rounds) {
        simulator_.end_faults();
        enter(Phase::Recovery);
    } else if (phase_ == Phase::Recovery) {
        // Liveness: once faults stop, a new write must reach every node.
        if (simulator_.applied_everywhere(final_command)) {
            enter(Phase::Settling);
        } else {
            raft::require(phase_rounds_ < recovery_rounds,
                          "cluster did not recover after faults stopped");
        }
    } else if (phase_ == Phase::Settling && phase_rounds_ == settle_rounds) {
        // Clients have now looked around for a while, so a lost write gets noticed.
        if (const std::optional<std::string> key = check::find_violation(simulator_.history())) {
            failure_ = "history is not linearizable for key " + *key;
        }
        enter(Phase::Done);
    }
}

void SeedRun::enter(Phase phase) {
    phase_ = phase;
    phase_rounds_ = 0;
}

RunResult SeedRun::result() const {
    return {failure_, rounds_, simulator_.trace_hash(), simulator_.stats()};
}

RunResult run_seed(std::uint64_t seed, std::ostream* trace_output) {
    SeedRun run(seed, trace_output);
    while (run.phase() != SeedRun::Phase::Done) {
        run.step();
    }
    return run.result();
}

}  // namespace sim
