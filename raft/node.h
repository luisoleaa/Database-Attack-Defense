#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "raft/log.h"
#include "raft/random.h"
#include "raft/types.h"

namespace raft {

struct Config {
    NodeId id = 0;
    std::vector<NodeId> peers;  // Every other node in the cluster.
    std::uint64_t seed = 0;
    // Times are counted in ticks. Section 5.6: heartbeats must be much more
    // frequent than election timeouts.
    std::uint64_t heartbeat_interval = 2;
    std::uint64_t election_timeout_min = 10;
    std::uint64_t election_timeout_max = 19;
    // Keeps one message from growing without limit when a follower is far behind.
    std::uint64_t max_entries_per_append = 64;
    // How many such messages to send at once to a follower that is behind. With only
    // one per round trip, a busy cluster can add entries faster than it catches up.
    std::uint64_t max_appends_at_once = 4;
};

// One Raft server as pure logic. Each input returns an Output, and the caller must
// finish handling it, as described in types.h, before giving the next input.
class Node {
  public:
    // To restart after a crash, pass in the saved state and log.
    explicit Node(Config config, HardState saved = {}, std::vector<LogEntry> saved_log = {});

    Output tick();
    Output step(const Message& message);
    ProposeResult propose(std::string command);

    Role role() const { return role_; }
    Term term() const { return hard_state_.term; }
    std::optional<NodeId> leader() const { return leader_; }
    std::optional<NodeId> voted_for() const { return hard_state_.voted_for; }
    Index commit_index() const { return commit_index_; }
    const Log& log() const { return log_; }

  private:
    void handle(const Message& message, const VoteRequest& request);
    void handle(const Message& message, const VoteReply& reply);
    void handle(const Message& message, const AppendRequest& request);
    void handle(const Message& message, const AppendReply& reply);

    void start_election();
    void become_leader();
    void become_follower(Term term);
    void reset_election_timer();

    void send_append(NodeId to);
    void broadcast_append();
    void append_to_own_log(EntryKind kind, std::string command);
    void advance_commit_index();
    void commit_up_to(Index index);

    bool is_majority(std::size_t count) const;
    void set_hard_state(HardState next);
    void send(NodeId to, decltype(Message::body) body);
    Output take_output();

    Config config_;
    Random random_;

    // Figure 2, persistent state.
    HardState hard_state_;
    Log log_;

    // Volatile state.
    Role role_ = Role::Follower;
    std::optional<NodeId> leader_;
    Index commit_index_ = 0;
    std::uint64_t election_elapsed_ = 0;
    std::uint64_t election_timeout_ = 0;
    std::uint64_t heartbeat_elapsed_ = 0;

    // Candidates only. A set, so a duplicated reply cannot count twice.
    std::set<NodeId> votes_;

    // Leaders only. Figure 2, volatile state on leaders.
    struct Progress {
        Index next_index = 1;   // The next entry to send. A guess, corrected on failure.
        Index match_index = 0;  // Known to match our log up to here. Never a guess.
    };
    std::map<NodeId, Progress> progress_;

    Output output_;  // Collects the results of the input being handled.
};

}  // namespace raft
