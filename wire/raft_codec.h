#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "raft/types.h"
#include "wire/bytes.h"

namespace wire {

void write_entries(Writer& out, const std::vector<raft::LogEntry>& entries);
std::vector<raft::LogEntry> read_entries(Reader& in);

std::string encode(const raft::Message& message);
std::optional<raft::Message> decode_message(std::string_view bytes);  // Empty if malformed.

}  // namespace wire
