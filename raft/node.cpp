#include "raft/node.h"

#include <algorithm>
#include <utility>

#include "raft/require.h"

namespace raft {

Node::Node(Config config, HardState saved, std::vector<LogEntry> saved_log)
    : config_(std::move(config)),
      random_(config_.seed),
      hard_state_(saved),
      log_(std::move(saved_log)) {
    require(config_.max_entries_per_append > 0 && config_.max_appends_at_once > 0,
            "append limits must be positive");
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
    require(message.to == config_.id, "message delivered to the wrong node");
    // Figure 2, All Servers: a higher term always turns us into a follower (5.1).
    if (message.term > hard_state_.term) {
        become_follower(message.term);
    }
    // std::visit looks at which type the variant holds and calls the matching
    // handle() overload. Forgetting a type would be a compile error.
    std::visit([&](const auto& body) { handle(message, body); }, message.body);
    return take_output();
}

ProposeResult Node::propose(std::string command) {
    if (role_ != Role::Leader) {
        return {std::nullopt, take_output()};
    }
    // Figure 2, Leaders: append a client's command to our own log, then replicate it.
    append_to_own_log(EntryKind::Command, std::move(command));
    broadcast_append();
    return {log_.last_index(), take_output()};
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
    // Figure 2, volatile state on leaders: reset after every election.
    progress_.clear();
    for (const NodeId peer : config_.peers) {
        progress_[peer] = Progress{log_.last_index() + 1, 0};
    }
    // Section 8: start the term with an empty entry. We may not commit entries from
    // older terms by themselves (5.4.2), but once this one commits, so do they.
    append_to_own_log(EntryKind::NoOp, "");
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
    election_timeout_ = random_.between(config_.election_timeout_min, config_.election_timeout_max);
}

// ---------------------------------------------------------------- Replication

void Node::broadcast_append() {
    heartbeat_elapsed_ = 0;
    for (const NodeId peer : config_.peers) {
        send_append(peer);
    }
}

void Node::send_append(NodeId to) {
    // Figure 2, Leaders: send entries starting at next_index, in messages of limited size.
    const Progress& progress = progress_.at(to);
    // Until something matches, next_index is only a guess, so try a single message.
    const std::uint64_t message_count = progress.match_index > 0 ? config_.max_appends_at_once : 1;
    // prev_index is the entry just before the ones we send. It lets the follower check
    // that our logs line up (5.3).
    Index prev_index = progress.next_index - 1;
    for (std::uint64_t i = 0; i < message_count; ++i) {
        const std::optional<Term> prev_term = log_.term_at(prev_index);
        require(prev_term.has_value(), "next_index is past the end of the log");
        // Compared as a count, because adding a huge limit to an index would overflow.
        const Index last =
            prev_index + std::min(log_.last_index() - prev_index, config_.max_entries_per_append);
        send(to, AppendRequest{prev_index, *prev_term, log_.slice(prev_index + 1, last),
                               commit_index_});
        if (last == log_.last_index()) {
            return;  // Nothing left. With no new entries, that one message was a heartbeat.
        }
        prev_index = last;
    }
}

void Node::append_to_own_log(EntryKind kind, std::string command) {
    require(!output_.log_change.has_value(), "one input changed the log twice");
    output_.log_change = log_.append(hard_state_.term, kind, std::move(command));
    advance_commit_index();  // Only matters in a cluster of one.
}

void Node::handle(const Message& message, const AppendRequest& request) {
    // Figure 2, AppendEntries receiver step 1: refuse an old leader. Our reply
    // carries the newer term, which makes it step down.
    if (message.term < hard_state_.term) {
        send(message.from, AppendReply{false, 0, request.prev_index});
        return;
    }
    // Election Safety (5.2): a term has at most one leader, so this cannot be us.
    require(role_ != Role::Leader, "two leaders in one term");
    // Figure 2, Candidates: someone else won this term.
    become_follower(message.term);
    leader_ = message.from;
    reset_election_timer();  // Figure 2, Followers: heard from the current leader.

    // Step 2: refuse if our log does not contain the entry just before the new ones.
    if (log_.term_at(request.prev_index) != request.prev_term) {
        send(message.from, AppendReply{false, 0, request.prev_index});
        return;
    }
    // Log Matching (5.3) assumes that the new entries directly follow prev_index. If they
    // do not, the message is damaged, and using it would corrupt our log.
    for (std::size_t i = 0; i < request.entries.size(); ++i) {
        require(request.entries[i].index == request.prev_index + 1 + i,
                "appended entries do not follow each other");
    }
    // Steps 3 and 4: delete conflicts, append what is missing.
    output_.log_change = log_.merge(request.entries);
    // State Machine Safety (5.4.3): a committed entry can never be in conflict.
    require(!output_.log_change || output_.log_change->from_index > commit_index_,
            "a committed entry was overwritten");

    // Step 5: "index of last new entry" is the last one this request proved to match.
    // Anything after it in our log may be a leftover the leader does not have.
    const Index match_index = request.prev_index + request.entries.size();
    commit_up_to(std::min(request.leader_commit, match_index));
    send(message.from, AppendReply{true, match_index, 0});
}

void Node::handle(const Message& message, const AppendReply& reply) {
    // Ignore replies from an earlier term, or if we no longer lead.
    if (message.term < hard_state_.term || role_ != Role::Leader) {
        return;
    }
    Progress& progress = progress_.at(message.from);
    if (reply.success) {
        // It only confirms what we sent in this term, and we never delete our own entries
        // (Leader Append-Only, 5.3). A larger number would make us count missing copies.
        require(reply.match_index <= log_.last_index(), "a follower claims entries we never had");
        // Figure 2, Leaders: update nextIndex and matchIndex. Replies can arrive out
        // of order, so an older one must never move them backwards.
        const bool advanced = reply.match_index > progress.match_index;
        progress.match_index = std::max(progress.match_index, reply.match_index);
        progress.next_index = std::max(progress.next_index, progress.match_index + 1);
        advance_commit_index();
        // The size limit may have left entries over, so continue without waiting for the
        // next heartbeat. Duplicated replies do not advance, so they send nothing extra.
        if (advanced && progress.next_index <= log_.last_index()) {
            send_append(message.from);
        }
        return;
    }
    // Figure 2, Leaders: on a mismatch, step back one entry and retry. Skip this if the
    // refusal is not about our latest guess: it is late or duplicated.
    const bool about_current_guess = reply.rejected_index + 1 == progress.next_index;
    if (about_current_guess && progress.next_index > progress.match_index + 1) {
        --progress.next_index;
        send_append(message.from);
    }
}

void Node::advance_commit_index() {
    // Figure 2, Leaders, last rule. Try the newest entry first. Terms never decrease
    // along the log, so stop at the first entry from an older term: counting copies
    // is only safe for our own term (5.4.2, Figure 8). Older ones commit along with it.
    for (Index index = log_.last_index(); index > commit_index_; --index) {
        if (log_.term_at(index) != hard_state_.term) {
            return;
        }
        std::size_t copies = 1;  // Our own, saved before any message is sent.
        for (const auto& [peer, progress] : progress_) {
            if (progress.match_index >= index) {
                ++copies;
            }
        }
        if (is_majority(copies)) {
            commit_up_to(index);
            return;
        }
    }
}

void Node::commit_up_to(Index index) {
    if (index <= commit_index_) {
        return;  // Figure 2: commitIndex only increases.
    }
    // Figure 2, All Servers: apply newly committed entries in log order.
    output_.committed = log_.slice(commit_index_ + 1, index);
    commit_index_ = index;
}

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
