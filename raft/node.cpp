#include "raft/node.h"

#include <cassert>
#include <utility>

namespace raft {

Node::Node(Config config, HardState saved, std::vector<LogEntry> saved_log)
    : config_(std::move(config)),
      random_(config_.seed),
      hard_state_(saved),
      log_(std::move(saved_log)) {
    reset_election_timer();
}

// ---------------------------------------------------------------- Inputs

Output Node::tick() {
    if (role_ == Role::Leader) {
        // Figure 2, Leaders: send heartbeats during idle periods.
        ++heartbeat_elapsed_;
        if (heartbeat_elapsed_ >= config_.heartbeat_interval) {
            broadcast_append();
        }
    } else {
        // Figure 2, Followers and Candidates: when the timer runs out, start an election.
        ++election_elapsed_;
        if (election_elapsed_ >= election_timeout_) {
            start_election();
        }
    }
    return take_output();
}

Output Node::step(const Message& message) {
    assert(message.to == config_.id);
    // Figure 2, All Servers: a higher term always turns us into a follower (5.1).
    if (message.term > hard_state_.term) {
        become_follower(message.term);
    }
    // std::visit looks at which type the variant holds and calls the matching
    // handle() overload. Forgetting a type would be a compile error.
    std::visit([&](const auto& body) { handle(message, body); }, message.body);
    return take_output();
}

// ---------------------------------------------------------------- Elections

void Node::start_election() {
    // Figure 2, Candidates: raise the term, vote for self, reset the timer, ask for votes.
    role_ = Role::Candidate;
    leader_.reset();
    set_hard_state({hard_state_.term + 1, config_.id});
    votes_ = {config_.id};
    reset_election_timer();
    if (is_majority(votes_.size())) {
        become_leader();  // A cluster of one needs no other votes.
        return;
    }
    for (const NodeId peer : config_.peers) {
        send(peer, VoteRequest{log_.last_index(), log_.last_term()});
    }
}

void Node::handle(const Message& message, const VoteRequest& request) {
    // Figure 2, RequestVote receiver step 1: refuse an old term.
    const bool current = message.term == hard_state_.term;
    // Step 2: one vote per term, first come first served (5.2). Repeating the same
    // vote is fine, because the first reply may have been lost.
    const bool vote_available =
        !hard_state_.voted_for.has_value() || hard_state_.voted_for == message.from;
    // Step 2: never elect a node that may be missing committed entries (5.4.1).
    const bool up_to_date = log_.is_up_to_date(request.last_log_index, request.last_log_term);

    const bool granted = current && vote_available && up_to_date;
    if (granted) {
        set_hard_state({hard_state_.term, message.from});
        reset_election_timer();  // Figure 2, Followers: granting a vote resets the timer.
    }
    send(message.from, VoteReply{granted});
}

void Node::handle(const Message& message, const VoteReply& reply) {
    // Ignore late replies: from an old term, or after the election is over.
    if (message.term < hard_state_.term || role_ != Role::Candidate || !reply.granted) {
        return;
    }
    votes_.insert(message.from);
    if (is_majority(votes_.size())) {
        become_leader();  // Figure 2, Candidates: votes from a majority.
    }
}

void Node::become_leader() {
    role_ = Role::Leader;
    leader_ = config_.id;
    broadcast_append();  // Figure 2, Leaders: announce the win at once.
}

void Node::become_follower(Term term) {
    if (term > hard_state_.term) {
        set_hard_state({term, std::nullopt});  // A new term brings a fresh vote.
        leader_.reset();
    }
    // A follower's running timer is left alone here: a higher term by itself is not
    // a reason to wait longer. A leader had no timer running, so it starts one.
    if (role_ == Role::Leader) {
        reset_election_timer();
    }
    role_ = Role::Follower;
}

void Node::reset_election_timer() {
    election_elapsed_ = 0;
    // Section 5.2: random timeouts make split votes rare and quickly resolved.
    election_timeout_ =
        random_.between(config_.election_timeout_min, config_.election_timeout_max);
}

// ---------------------------------------------------------------- Replication

void Node::broadcast_append() {
    heartbeat_elapsed_ = 0;
    for (const NodeId peer : config_.peers) {
        send_append(peer);
    }
}

void Node::send_append(NodeId to) { send(to, AppendRequest{}); }

void Node::handle(const Message& message, const AppendRequest& request) {
    // Figure 2, AppendEntries receiver step 1: refuse an old leader. Our reply
    // carries the newer term, which makes it step down.
    if (message.term < hard_state_.term) {
        send(message.from, AppendReply{false, 0, request.prev_index});
        return;
    }
    // Election Safety (5.2): a term has at most one leader, so this cannot be us.
    assert(role_ != Role::Leader);
    // Figure 2, Candidates: someone else won this term.
    become_follower(message.term);
    leader_ = message.from;
    reset_election_timer();  // Figure 2, Followers: heard from the current leader.
}

void Node::handle(const Message&, const AppendReply&) {}

// ---------------------------------------------------------------- Helpers

bool Node::is_majority(std::size_t count) const {
    const std::size_t cluster_size = config_.peers.size() + 1;
    return count > cluster_size / 2;
}

void Node::set_hard_state(HardState next) {
    if (next == hard_state_) {
        return;  // Nothing new to save.
    }
    hard_state_ = next;
    output_.hard_state = next;
}

void Node::send(NodeId to, decltype(Message::body) body) {
    output_.messages.push_back(Message{config_.id, to, hard_state_.term, std::move(body)});
}

Output Node::take_output() {
    // std::exchange returns the old value and leaves a fresh empty Output behind.
    return std::exchange(output_, Output{});
}

}  // namespace raft
