#pragma once

#include <optional>
#include <set>
#include <utility>

#include "kv/command.h"
#include "kv/store.h"
#include "raft/types.h"

namespace kv {

struct Reply {
    ClientId client = 0;
    RequestId request = 0;
    Result result;
};

// One node's store, plus the clients waiting on this node for an answer. Everything
// here is lost in a crash and rebuilt by applying the log again.
class Replica {
  public:
    // Call after the leader accepts a request.
    void wait_for(ClientId client, RequestId request) { waiting_.emplace(client, request); }

    // Applies one committed entry. Returns a reply if a client here is waiting for it.
    // Answering only at this point is what makes an answer safe: the entry is committed.
    std::optional<Reply> apply(const raft::LogEntry& entry);

    const Store& store() const { return store_; }

  private:
    Store store_;
    std::set<std::pair<ClientId, RequestId>> waiting_;
};

}  // namespace kv
