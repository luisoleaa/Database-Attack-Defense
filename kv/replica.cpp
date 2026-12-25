#include "kv/replica.h"

#include "raft/require.h"

namespace kv {

std::optional<Reply> Replica::apply(const raft::LogEntry& entry) {
    if (entry.kind == raft::EntryKind::NoOp) {
        return std::nullopt;
    }
    const std::optional<Command> command = decode(entry.command);
    raft::require(command.has_value(), "the log contains a malformed command");
    const std::optional<Result> result = store_.apply(*command);
    const bool was_waiting = waiting_.erase({command->client, command->request}) > 0;
    if (!result || !was_waiting) {
        return std::nullopt;
    }
    return Reply{command->client, command->request, *result};
}

}  // namespace kv
