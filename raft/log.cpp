#include "raft/log.h"

#include <cstddef>
#include <utility>

#include "raft/require.h"

namespace raft {

// std::move hands over the vector's memory instead of copying every entry.
Log::Log(std::vector<LogEntry> entries) : entries_(std::move(entries)) {
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        require(entries_[i].index == i + 1, "saved log has a gap");
    }
}

std::optional<Term> Log::term_at(Index index) const {
    if (index == 0) {
        return 0;
    }
    if (index > last_index()) {
        return std::nullopt;
    }
    return entries_[static_cast<std::size_t>(index - 1)].term;
}

std::vector<LogEntry> Log::slice(Index first, Index last) const {
    require(first >= 1 && last <= last_index(), "log slice out of range");
    std::vector<LogEntry> result;
    for (Index index = first; index <= last; ++index) {
        result.push_back(entries_[static_cast<std::size_t>(index - 1)]);
    }
    return result;
}

bool Log::is_up_to_date(Index candidate_last_index, Term candidate_last_term) const {
    // Section 5.4.1: the later last term wins. With equal terms, the longer log wins.
    if (candidate_last_term != last_term()) {
        return candidate_last_term > last_term();
    }
    return candidate_last_index >= last_index();
}

LogChange Log::append(Term term, EntryKind kind, std::string command) {
    LogEntry entry{term, last_index() + 1, kind, std::move(command)};
    entries_.push_back(entry);
    return LogChange{entry.index, {entry}};
}

std::optional<LogChange> Log::merge(const std::vector<LogEntry>& incoming) {
    for (std::size_t i = 0; i < incoming.size(); ++i) {
        const Index index = incoming[i].index;
        require(index >= 1 && index <= last_index() + 1, "appended entries leave a gap");
        if (term_at(index) == incoming[i].term) {
            continue;  // Already have it. Same index and term means same entry (5.3).
        }
        // Figure 2, step 3: only a real conflict deletes entries, along with all
        // that follow. When index is just past the end, nothing is deleted.
        entries_.resize(static_cast<std::size_t>(index - 1));
        // Figure 2, step 4: append the entries we do not have.
        LogChange change{index, {}};
        for (std::size_t j = i; j < incoming.size(); ++j) {
            entries_.push_back(incoming[j]);
            change.entries.push_back(incoming[j]);
        }
        return change;
    }
    return std::nullopt;
}

}  // namespace raft
