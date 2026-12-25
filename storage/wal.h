#pragma once

#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

#include "raft/types.h"
#include "storage/file.h"

namespace storage {

// A write-ahead log: a file that only grows, holding every change to a node's saved
// state in order. Reading it from the start rebuilds the state.
//
// Each save() is one record: payload length (4 bytes), checksum of the length and
// payload (4 bytes), payload.
class Wal {
  public:
    // Opens or creates the file and rebuilds the state.
    //
    // A half-written record at the end is normal after a crash. save() never returned
    // for it, so nobody was promised anything, and it is removed. A damaged record with
    // more data after it is different: confirmed data may be gone, so this throws
    // instead of letting the node rejoin with a gap in its memory.
    explicit Wal(const std::filesystem::path& path);

    // Returns only once the change is safely on disk. If it throws, what reached the
    // disk is unknown, so the node must stop and rebuild its state from the file.
    void save(const std::optional<raft::HardState>& state,
              const std::optional<raft::LogChange>& change);

    // What the file held when it was opened.
    const raft::HardState& recovered_state() const { return state_; }
    const std::vector<raft::LogEntry>& recovered_log() const { return log_; }

  private:
    void apply(std::string_view payload);

    File file_;
    raft::HardState state_;
    std::vector<raft::LogEntry> log_;
};

}  // namespace storage
