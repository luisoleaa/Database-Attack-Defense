#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace raft {

// Fixed sizes, because std::size_t is only 32 bits in WebAssembly.
using NodeId = std::uint32_t;
using Term = std::uint64_t;
using Index = std::uint64_t;  // The first log entry has index 1; 0 means "before the log".

enum class Role { Follower, Candidate, Leader };

enum class EntryKind {
    NoOp,     // Added by a new leader (section 8). The key-value store skips it.
    Command,  // Came from a client.
};

struct LogEntry {
    Term term = 0;
    Index index = 0;
    EntryKind kind = EntryKind::Command;
    std::string command;

    // "= default" asks the compiler to compare every field for us.
    bool operator==(const LogEntry&) const = default;
};

// Figure 2, "Persistent state on all servers" (the log is saved separately).
struct HardState {
    Term term = 0;
    std::optional<NodeId> voted_for;

    bool operator==(const HardState&) const = default;
};

// Figure 2, RequestVote RPC. The sender's term and ID are in Message.
struct VoteRequest {
    Index last_log_index = 0;
    Term last_log_term = 0;
};

struct VoteReply {
    bool granted = false;
};

// Figure 2, AppendEntries RPC. With no entries it is a heartbeat.
struct AppendRequest {
    Index prev_index = 0;
    Term prev_term = 0;
    std::vector<LogEntry> entries;
    Index leader_commit = 0;
};

// Figure 2 replies only "success". Messages here can be late or duplicated, so
// the reply also says which part of the log it is about.
struct AppendReply {
    bool success = false;
    Index match_index = 0;     // On success: our log equals the leader's up to here.
    Index rejected_index = 0;  // On failure: the prev_index that did not match.
};

struct Message {
    NodeId from = 0;
    NodeId to = 0;
    Term term = 0;
    // A variant holds exactly one of these types at a time.
    std::variant<VoteRequest, VoteReply, AppendRequest, AppendReply> body;
};

// "Delete every saved entry at from_index or later, then add these."
struct LogChange {
    Index from_index = 0;
    std::vector<LogEntry> entries;
};

// What the caller must do after each input, in this order, before the next input:
//   1. save hard_state and log_change, and sync them to disk
//   2. send messages
//   3. apply committed
// Figure 2: persistent state is "updated on stable storage before responding".
struct Output {
    std::optional<HardState> hard_state;  // Empty means nothing changed.
    std::optional<LogChange> log_change;
    std::vector<Message> messages;
    std::vector<LogEntry> committed;
};

struct ProposeResult {
    std::optional<Index> index;  // Empty means refused: this node is not the leader.
    Output output;
};

}  // namespace raft
