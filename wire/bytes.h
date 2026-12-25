#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace wire {

// Turns values into bytes that mean the same on every machine: numbers are written
// one byte at a time, lowest first, and text is written after its length.
class Writer {
  public:
    void number(std::uint64_t value);
    void text(std::string_view value);
    std::string take() { return std::move(bytes_); }

  private:
    std::string bytes_;
};

// Reads the same values back. After any failed read, every later read fails too, so
// it is enough to check finished() once at the end. string_view does not own its
// bytes: they must outlive the Reader.
class Reader {
  public:
    explicit Reader(std::string_view bytes) : rest_(bytes) {}

    std::uint64_t number();                         // 0 after a failure.
    std::uint64_t number_up_to(std::uint64_t max);  // Fails if the value is larger.
    std::string text();                             // Empty after a failure.
    bool failed() const { return failed_; }

    // True if everything was read correctly and nothing is left over.
    bool finished() const { return !failed_ && rest_.empty(); }

  private:
    std::string_view rest_;
    bool failed_ = false;
};

// CRC-32, to detect damaged or half-written data.
std::uint32_t checksum(std::string_view bytes);

}  // namespace wire
