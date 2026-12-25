#pragma once

#include <optional>
#include <vector>

#include "raft/types.h"

namespace raft {

// The replicated log. It hands out copies, never references, because growing a
// vector can move its contents and leave old references dangling.
class Log {
  public:
    Log() = default;
    explicit Log(std::vector<LogEntry> entries);

    Index last_index() const { return entries_.size(); }
    Term last_term() const { return entries_.empty() ? 0 : entries_.back().term; }

    // The term at an index. Index 0 has term 0. Empty if the log is too short.
    std::optional<Term> term_at(Index index) const;

    // Copies of entries first..last, including both ends. Empty if first > last.
    std::vector<LogEntry> slice(Index first, Index last) const;

    // Section 5.4.1: is a candidate's log at least as up-to-date as this one?
    bool is_up_to_date(Index candidate_last_index, Term candidate_last_term) const;

    // Adds one entry at the end and returns the change to save.
    LogChange append(Term term, EntryKind kind, std::string command);

    // Figure 2, AppendEntries receiver steps 3 and 4. The entries must directly
    // follow an index that already matches. Empty if there is nothing to change.
    std::optional<LogChange> merge(const std::vector<LogEntry>& incoming);

  private:
    std::vector<LogEntry> entries_;  // Entry with index i is at position i - 1.
};

}  // namespace raft
