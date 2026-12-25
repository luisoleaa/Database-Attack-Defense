#include "wire/bytes.h"

#include <array>
#include <cstddef>

namespace wire {

void Writer::number(std::uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8) {
        bytes_.push_back(static_cast<char>((value >> shift) & 0xFFU));
    }
}

void Writer::text(std::string_view value) {
    number(value.size());
    bytes_.append(value);
}

std::uint64_t Reader::number() {
    if (failed_ || rest_.size() < 8) {
        failed_ = true;
        return 0;
    }
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        value |= static_cast<std::uint64_t>(static_cast<unsigned char>(rest_[i])) << (8 * i);
    }
    rest_.remove_prefix(8);
    return value;
}

std::uint64_t Reader::number_up_to(std::uint64_t max) {
    const std::uint64_t value = number();
    if (value > max) {
        failed_ = true;
        return 0;
    }
    return value;
}

std::string Reader::text() {
    const std::uint64_t size = number();
    if (failed_ || size > rest_.size()) {
        failed_ = true;
        return "";
    }
    std::string value(rest_.substr(0, static_cast<std::size_t>(size)));
    rest_.remove_prefix(static_cast<std::size_t>(size));
    return value;
}

namespace {

// constexpr: the compiler works out this table while building the program.
constexpr std::array<std::uint32_t, 256> make_table() {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t value = i;
        for (int bit = 0; bit < 8; ++bit) {
            value = (value & 1U) != 0 ? (value >> 1U) ^ 0xEDB88320U : value >> 1U;
        }
        table[i] = value;
    }
    return table;
}

}  // namespace

std::uint32_t checksum(std::string_view bytes) {
    static constexpr std::array<std::uint32_t, 256> table = make_table();
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const char c : bytes) {
        crc = table[(crc ^ static_cast<unsigned char>(c)) & 0xFFU] ^ (crc >> 8U);
    }
    return crc ^ 0xFFFFFFFFU;
}

}  // namespace wire
