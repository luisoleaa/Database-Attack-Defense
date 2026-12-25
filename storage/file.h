#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace storage {

// A file for appending, closed automatically when this object is destroyed (RAII).
// Every failure throws std::system_error.
class File {
  public:
    // Creates the file if needed, and makes sure its name survives a power failure.
    explicit File(const std::filesystem::path& path);
    ~File();
    File(const File&) = delete;
    File& operator=(const File&) = delete;

    std::string read_all();
    void append(std::string_view bytes);
    void truncate(std::uint64_t size);

    // fsync: returns only once everything written is on the disk itself. Without it,
    // the data may still be only in the operating system's memory.
    void sync();

  private:
    int descriptor_ = -1;
};

}  // namespace storage
