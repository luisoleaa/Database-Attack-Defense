#include "sim/trace.h"

#include <variant>

namespace sim {

namespace {

std::string_view name_of(const raft::VoteRequest&) { return "VoteRequest"; }
std::string_view name_of(const raft::VoteReply&) { return "VoteReply"; }
std::string_view name_of(const raft::AppendRequest&) { return "AppendRequest"; }
std::string_view name_of(const raft::AppendReply&) { return "AppendReply"; }

void add_fields(Trace::Fields& fields, const raft::VoteRequest& body) {
    fields.emplace_back("last_index", body.last_log_index);
    fields.emplace_back("last_term", body.last_log_term);
}
void add_fields(Trace::Fields& fields, const raft::VoteReply& body) {
    fields.emplace_back("granted", body.granted ? 1 : 0);
}
void add_fields(Trace::Fields& fields, const raft::AppendRequest& body) {
    fields.emplace_back("prev_index", body.prev_index);
    fields.emplace_back("prev_term", body.prev_term);
    fields.emplace_back("entries", body.entries.size());
    fields.emplace_back("commit", body.leader_commit);
}
void add_fields(Trace::Fields& fields, const raft::AppendReply& body) {
    fields.emplace_back("success", body.success ? 1 : 0);
    fields.emplace_back("match", body.match_index);
    fields.emplace_back("rejected", body.rejected_index);
}

}  // namespace

void Trace::event(std::uint64_t time, std::string_view what, const Fields& fields) {
    mix(time);
    mix(what);
    for (const auto& [name, value] : fields) {
        mix(name);
        mix(value);
    }
    if (out_ == nullptr) {
        return;
    }
    *out_ << "t=" << time << ' ' << what;
    for (const auto& [name, value] : fields) {
        *out_ << ' ' << name << '=' << value;
    }
    *out_ << '\n';
}

void Trace::message(std::uint64_t time, std::string_view what, const raft::Message& message) {
    Fields fields = {{"from", message.from}, {"to", message.to}, {"term", message.term}};
    std::visit(
        [&](const auto& body) {
            fields.emplace_back(name_of(body), 1);  // Prints as "VoteRequest=1".
            add_fields(fields, body);
        },
        message.body);
    event(time, what, fields);
}

// FNV-1a, one byte at a time, so the result does not depend on the machine.
void Trace::mix(std::uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8) {
        hash_ ^= (value >> shift) & 0xFFU;
        hash_ *= 0x100000001B3U;
    }
}

void Trace::mix(std::string_view text) {
    for (const char c : text) {
        hash_ ^= static_cast<unsigned char>(c);
        hash_ *= 0x100000001B3U;
    }
}

}  // namespace sim
