#include "storage/wal.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

#include "wire/bytes.h"
#include "wire/raft_codec.h"

namespace storage {

namespace {

constexpr std::size_t header_size = 8;

void put_u32(std::string& out, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<char>((value >> shift) & 0xFFU));
    }
}

std::uint32_t get_u32(std::string_view in) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        value |= static_cast<std::uint32_t>(static_cast<unsigned char>(in[i])) << (8 * i);
    }
    return value;
}

std::string make_record(std::string_view payload) {
    if (payload.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw std::length_error("write-ahead log record is too large");
    }
    std::string length;
    put_u32(length, static_cast<std::uint32_t>(payload.size()));
    std::string record = length;
    put_u32(record, wire::checksum(length + std::string(payload)));
    record.append(payload);
    return record;
}

}  // namespace

Wal::Wal(const std::filesystem::path& path) : file_(path) {
    const std::string bytes = file_.read_all();
    const std::string_view all = bytes;
    std::size_t position = 0;
    while (position < all.size()) {
        const std::string_view rest = all.substr(position);
        if (rest.size() < header_size) {
            break;  // Half a header.
        }
        const std::size_t length = get_u32(rest);
        if (length > rest.size() - header_size) {
            break;  // Half a payload.
        }
        const std::string_view payload = rest.substr(header_size, length);
        const std::uint32_t expected = get_u32(rest.substr(4));
        if (wire::checksum(std::string(rest.substr(0, 4)) + std::string(payload)) != expected) {
            if (rest.size() == header_size + length) {
                break;  // The last record has its full size, but not all of its data.
            }
            throw std::runtime_error("write-ahead log is damaged before its end");
        }
        apply(payload);
        position += header_size + length;
    }
    if (position < all.size()) {
        file_.truncate(position);
        file_.sync();
    }
}

void Wal::save(const std::optional<raft::HardState>& state,
               const std::optional<raft::LogChange>& change) {
    if (!state && !change) {
        return;
    }
    wire::Writer payload;
    payload.number(state ? 1 : 0);
    if (state) {
        payload.number(state->term);
        payload.number(state->voted_for ? 1 : 0);
        payload.number(state->voted_for.value_or(0));
    }
    payload.number(change ? 1 : 0);
    if (change) {
        payload.number(change->from_index);
        wire::write_entries(payload, change->entries);
    }
    file_.append(make_record(payload.take()));
    file_.sync();
}

void Wal::apply(std::string_view payload) {
    wire::Reader in(payload);
    if (in.number_up_to(1) == 1) {
        state_.term = in.number();
        const bool voted = in.number_up_to(1) == 1;
        const auto vote =
            static_cast<raft::NodeId>(in.number_up_to(std::numeric_limits<raft::NodeId>::max()));
        state_.voted_for = voted ? std::optional(vote) : std::nullopt;
    }
    if (in.number_up_to(1) == 1) {
        const raft::Index from_index = in.number();
        const std::vector<raft::LogEntry> entries = wire::read_entries(in);
        if (in.failed() || from_index < 1 || from_index > log_.size() + 1) {
            throw std::runtime_error("write-ahead log holds an impossible record");
        }
        log_.resize(static_cast<std::size_t>(from_index - 1));
        log_.insert(log_.end(), entries.begin(), entries.end());
    }
    if (!in.finished()) {
        throw std::runtime_error("write-ahead log holds an impossible record");
    }
}

}  // namespace storage
