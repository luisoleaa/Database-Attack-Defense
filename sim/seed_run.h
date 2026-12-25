#pragma once

#include <cstdint>
#include <optional>
#include <ostream>
#include <string>

#include "sim/simulator.h"

namespace sim {

struct RunResult {
    std::optional<std::string> failure;  // Empty means no rule was broken.
    std::uint64_t rounds = 0;
    std::uint64_t trace_hash = 0;
    Stats stats;
};

// The full scenario for one seed, one round at a time: faults, then recovery, then a
// calm period, then the linearizability check. The fuzzer and the browser both use
// this, so a seed does the same thing in each.
class SeedRun {
  public:
    enum class Phase { Faults, Recovery, Settling, Done };

    explicit SeedRun(std::uint64_t seed, std::ostream* trace_output = nullptr)
        : simulator_(seed, trace_output) {}

    void step();  // Does nothing once the phase is Done.

    Phase phase() const { return phase_; }
    const Simulator& simulator() const { return simulator_; }
    RunResult result() const;

  private:
    void advance();
    void enter(Phase phase);

    Simulator simulator_;
    Phase phase_ = Phase::Faults;
    std::uint64_t rounds_ = 0;
    std::uint64_t phase_rounds_ = 0;
    std::optional<std::string> failure_;
};

// Runs one seed to the end.
RunResult run_seed(std::uint64_t seed, std::ostream* trace_output = nullptr);

}  // namespace sim
