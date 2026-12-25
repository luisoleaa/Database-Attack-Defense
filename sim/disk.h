#pragma once

#include <optional>
#include <vector>

#include "raft/types.h"

namespace sim {

// A fake disk. Like a real one, it does not keep a write until sync() is called.
class Disk {
  public:
    void write(const std::optional<raft::HardState>& state,
               const std::optional<raft::LogChange>& change);
    void sync();   // Makes all writes so far durable.
    void crash();  // Loses every write since the last sync.

    // What a restarted node would read.
    const raft::HardState& state() const { return state_; }
    const std::vector<raft::LogEntry>& log() const { return log_; }

  private:
    struct Write {
        std::optional<raft::HardState> state;
        std::optional<raft::LogChange> change;
    };

    raft::HardState state_;
    std::vector<raft::LogEntry> log_;
    std::vector<Write> unsynced_;
};

}  // namespace sim
