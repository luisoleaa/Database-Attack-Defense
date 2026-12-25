#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace kv {

using ClientId = std::uint64_t;
using RequestId = std::uint64_t;

enum class Operation : std::uint8_t { Get = 0, Set = 1, Delete = 2, Cas = 3 };

struct Command {
    // Together these name one request. A retry reuses both, so it can be recognized.
    ClientId client = 0;
    RequestId request = 0;  // Each client counts up from 1.

    Operation operation = Operation::Get;
    std::string key;
    std::string value;                    // Set and Cas: the new value.
    std::optional<std::string> expected;  // Cas: the required old value. Empty: key is absent.

    bool operator==(const Command&) const = default;
};

struct Result {
    // Get and Delete: the key existed. Cas: the swap happened. Set: always true.
    bool ok = false;
    std::optional<std::string> value;  // Get only: the value, if the key existed.

    bool operator==(const Result&) const = default;
};

// Raft stores commands as plain bytes. decode returns empty for malformed input.
std::string encode(const Command& command);
std::optional<Command> decode(std::string_view bytes);

}  // namespace kv
