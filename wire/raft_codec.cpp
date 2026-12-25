#include "wire/raft_codec.h"

#include <cstdint>
#include <limits>
#include <variant>

namespace wire {

namespace {

void write_body(Writer& out, const raft::VoteRequest& body) {
    out.number(body.last_log_index);
    out.number(body.last_log_term);
}
void write_body(Writer& out, const raft::VoteReply& body) { out.number(body.granted ? 1 : 0); }
void write_body(Writer& out, const raft::AppendRequest& body) {
    out.number(body.prev_index);
    out.number(body.prev_term);
    write_entries(out, body.entries);
    out.number(body.leader_commit);
}
void write_body(Writer& out, const raft::AppendReply& body) {
    out.number(body.success ? 1 : 0);
    out.number(body.match_index);
    out.number(body.rejected_index);
}

// Reads the body whose position in the variant is `type`. Braces guarantee that the
// fields are read from left to right.
decltype(raft::Message::body) read_body(Reader& in, std::uint64_t type) {
    switch (type) {
        case 0:
            return raft::VoteRequest{in.number(), in.number()};
        case 1:
            return raft::VoteReply{in.number_up_to(1) == 1};
        case 2:
            return raft::AppendRequest{in.number(), in.number(), read_entries(in), in.number()};
        default:
            return raft::AppendReply{in.number_up_to(1) == 1, in.number(), in.number()};
    }
}

}  // namespace

void write_entries(Writer& out, const std::vector<raft::LogEntry>& entries) {
    out.number(entries.size());
    for (const raft::LogEntry& entry : entries) {
        out.number(entry.term);
        out.number(entry.index);
        out.number(entry.kind == raft::EntryKind::Command ? 1 : 0);
        out.text(entry.command);
    }
}

std::vector<raft::LogEntry> read_entries(Reader& in) {
    std::vector<raft::LogEntry> entries;
    const std::uint64_t count = in.number();
    // Stops at the first failure, so a false count cannot use up all memory.
    for (std::uint64_t i = 0; i < count && !in.failed(); ++i) {
        const raft::Term term = in.number();
        const raft::Index index = in.number();
        const auto kind =
            in.number_up_to(1) == 1 ? raft::EntryKind::Command : raft::EntryKind::NoOp;
        entries.push_back({term, index, kind, in.text()});
    }
    return entries;
}

std::string encode(const raft::Message& message) {
    Writer out;
    out.number(message.from);
    out.number(message.to);
    out.number(message.term);
    out.number(message.body.index());
    std::visit([&](const auto& body) { write_body(out, body); }, message.body);
    return out.take();
}

std::optional<raft::Message> decode_message(std::string_view bytes) {
    constexpr std::uint64_t max_id = std::numeric_limits<raft::NodeId>::max();
    Reader in(bytes);
    raft::Message message;
    message.from = static_cast<raft::NodeId>(in.number_up_to(max_id));
    message.to = static_cast<raft::NodeId>(in.number_up_to(max_id));
    message.term = in.number();
    message.body = read_body(in, in.number_up_to(3));
    if (!in.finished()) {
        return std::nullopt;
    }
    return message;
}

}  // namespace wire
