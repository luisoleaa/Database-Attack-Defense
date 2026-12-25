#include "kv/command.h"

#include <cstddef>
#include <utility>

namespace kv {

namespace {

// Numbers are written one byte at a time, lowest first, so every machine agrees.
void put_number(std::string& out, std::uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8) {
        out.push_back(static_cast<char>((value >> shift) & 0xFFU));
    }
}

// The length comes first, so the text itself may contain any bytes.
void put_text(std::string& out, std::string_view text) {
    put_number(out, text.size());
    out.append(text);
}

std::optional<std::uint64_t> take_number(std::string_view& in) {
    if (in.size() < 8) {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        value |= static_cast<std::uint64_t>(static_cast<unsigned char>(in[i])) << (8 * i);
    }
    in.remove_prefix(8);
    return value;
}

std::optional<std::string> take_text(std::string_view& in) {
    const std::optional<std::uint64_t> size = take_number(in);
    if (!size || *size > in.size()) {
        return std::nullopt;
    }
    const std::size_t length = static_cast<std::size_t>(*size);
    std::string text(in.substr(0, length));
    in.remove_prefix(length);
    return text;
}

}  // namespace

std::string encode(const Command& command) {
    std::string out;
    put_number(out, command.client);
    put_number(out, command.request);
    put_number(out, static_cast<std::uint64_t>(command.operation));
    put_text(out, command.key);
    put_text(out, command.value);
    put_number(out, command.expected ? 1 : 0);
    if (command.expected) {
        put_text(out, *command.expected);
    }
    return out;
}

std::optional<Command> decode(std::string_view bytes) {
    const std::optional<std::uint64_t> client = take_number(bytes);
    const std::optional<std::uint64_t> request = take_number(bytes);
    const std::optional<std::uint64_t> operation = take_number(bytes);
    std::optional<std::string> key = take_text(bytes);
    std::optional<std::string> value = take_text(bytes);
    const std::optional<std::uint64_t> has_expected = take_number(bytes);
    if (!client || !request || !operation || *operation > 3 || !key || !value || !has_expected ||
        *has_expected > 1) {
        return std::nullopt;
    }
    Command command{*client,         *request,          static_cast<Operation>(*operation),
                    std::move(*key), std::move(*value), std::nullopt};
    if (*has_expected == 1) {
        command.expected = take_text(bytes);
        if (!command.expected) {
            return std::nullopt;
        }
    }
    if (!bytes.empty()) {
        return std::nullopt;
    }
    return command;
}

}  // namespace kv
