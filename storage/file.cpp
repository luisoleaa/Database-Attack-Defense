#include "storage/file.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <system_error>

#ifdef _WIN32
#include <io.h>
#endif

namespace storage {

namespace {

[[noreturn]] void fail(const char* action) {
    throw std::system_error(errno, std::generic_category(), action);
}

// The few calls that differ between Linux and Windows.
#ifdef _WIN32
int open_file(const std::filesystem::path& path) {
    return _wopen(path.c_str(), _O_RDWR | _O_CREAT | _O_BINARY, _S_IREAD | _S_IWRITE);
}
int sync_file(int descriptor) { return _commit(descriptor); }
int resize_file(int descriptor, std::uint64_t size) {
    return _chsize_s(descriptor, static_cast<__int64>(size));
}
void sync_directory(const std::filesystem::path&) {}  // Windows has no equivalent.
#else
int open_file(const std::filesystem::path& path) {
    return ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
}
int sync_file(int descriptor) { return ::fsync(descriptor); }
int resize_file(int descriptor, std::uint64_t size) {
    return ::ftruncate(descriptor, static_cast<off_t>(size));
}
// A new file's name is stored in its folder, which has to be synced separately.
void sync_directory(const std::filesystem::path& directory) {
    const int descriptor = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (descriptor < 0) {
        fail("open directory");
    }
    const int result = ::fsync(descriptor);
    ::close(descriptor);
    if (result != 0) {
        fail("sync directory");
    }
}
#endif

}  // namespace

File::File(const std::filesystem::path& path) : descriptor_(open_file(path)) {
    if (descriptor_ < 0) {
        fail("open file");
    }
    try {
        sync_directory(path.has_parent_path() ? path.parent_path() : ".");
    } catch (...) {
        ::close(descriptor_);  // The destructor does not run if a constructor throws.
        throw;
    }
}

File::~File() { ::close(descriptor_); }

std::string File::read_all() {
    if (::lseek(descriptor_, 0, SEEK_SET) < 0) {
        fail("seek");
    }
    std::string bytes;
    std::array<char, 65536> buffer{};
    while (true) {
        const auto count = ::read(descriptor_, buffer.data(), buffer.size());
        if (count < 0) {
            if (errno == EINTR) {
                continue;  // Interrupted by a signal. Try again.
            }
            fail("read");
        }
        if (count == 0) {
            return bytes;
        }
        bytes.append(buffer.data(), static_cast<std::size_t>(count));
    }
}

void File::append(std::string_view bytes) {
    if (::lseek(descriptor_, 0, SEEK_END) < 0) {
        fail("seek");
    }
    while (!bytes.empty()) {
        // One call may write only part of the data.
        constexpr std::size_t largest_write = std::size_t{1} << 30U;
        const auto size = static_cast<unsigned int>(std::min(bytes.size(), largest_write));
        const auto count = ::write(descriptor_, bytes.data(), size);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            fail("write");
        }
        bytes.remove_prefix(static_cast<std::size_t>(count));
    }
}

void File::truncate(std::uint64_t size) {
    if (resize_file(descriptor_, size) != 0) {
        fail("truncate");
    }
}

void File::sync() {
    if (sync_file(descriptor_) != 0) {
        fail("sync");
    }
}

}  // namespace storage
