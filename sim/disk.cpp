#include "sim/disk.h"

#include <cstddef>

#include "raft/require.h"

namespace sim {

void Disk::write(const std::optional<raft::HardState>& state,
                 const std::optional<raft::LogChange>& change) {
    unsynced_.push_back({state, change});
}

void Disk::sync() {
    for (const Write& write : unsynced_) {
        if (write.state) {
            state_ = *write.state;
        }
        if (write.change) {
            const std::size_t keep = static_cast<std::size_t>(write.change->from_index - 1);
            raft::require(keep <= log_.size(), "saved log change leaves a gap");
            log_.resize(keep);
            log_.insert(log_.end(), write.change->entries.begin(), write.change->entries.end());
        }
    }
    unsynced_.clear();
}

void Disk::crash() { unsynced_.clear(); }

}  // namespace sim
