// Memory-mapped FileSource for Windows and POSIX.
//
// The whole file is mapped read-only. Pages are loaded on demand by the OS,
// so files larger than RAM work as long as they fit in the address space.
// Note: if another process truncates the file while it is mapped, accessing
// the vanished pages raises SIGBUS / an access violation; this is inherent to
// memory mapping. Use IoMode::buffered for files that may shrink.

#include "detail/io/file_source.hpp"

#include "detail/util/path.hpp"

#include <mdf/error.hpp>

#include <cstring>
#include <format>
#include <limits>
#include <system_error>

#if defined(_WIN32)
#define MDF_HAVE_MMAP 1
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__unix__) || defined(__APPLE__)
#define MDF_HAVE_MMAP 1
#include <cerrno>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#define MDF_HAVE_MMAP 0
#endif

namespace mdf::detail {

bool memory_mapping_supported() noexcept
{
    return MDF_HAVE_MMAP != 0;
}

#if MDF_HAVE_MMAP

namespace {

[[noreturn]] void throw_os_error(std::error_code ec, std::string_view what, const std::filesystem::path& path)
{
    throw Error(ec, std::format("{} '{}'", what, path_to_utf8(path)));
}

/// On 32-bit platforms a file may be larger than the address space.
void check_addressable([[maybe_unused]] std::uint64_t size, [[maybe_unused]] const std::filesystem::path& path)
{
    if constexpr (sizeof(std::size_t) < sizeof(std::uint64_t)) {
        if (size > std::numeric_limits<std::size_t>::max()) {
            throw Error(errc::unsupported_feature,
                        std::format("file '{}' exceeds the address space", path_to_utf8(path)));
        }
    }
}

#if defined(_WIN32)

std::error_code last_os_error() noexcept
{
    return {static_cast<int>(::GetLastError()), std::system_category()};
}

/// Closes a Win32 handle on scope exit.
class HandleGuard
{
public:
    explicit HandleGuard(HANDLE h) noexcept : handle_(h) {}
    ~HandleGuard()
    {
        if (handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE) {
            ::CloseHandle(handle_);
        }
    }
    HandleGuard(const HandleGuard&) = delete;
    HandleGuard& operator=(const HandleGuard&) = delete;

private:
    HANDLE handle_;
};

#else

std::error_code last_os_error() noexcept
{
    return {errno, std::system_category()};
}

#endif

class MappedFile final : public FileSource
{
public:
    explicit MappedFile(const std::filesystem::path& path) : FileSource(path) { map(); }

    ~MappedFile() override { unmap(); }

    [[nodiscard]] std::uint64_t size() const noexcept override { return size_; }

    void read(std::uint64_t offset, std::span<std::byte> dst) const override
    {
        check_range(offset, dst.size());
        if (!dst.empty()) {
            std::memcpy(dst.data(), data_ + offset, dst.size());
        }
    }

    [[nodiscard]] std::span<const std::byte> view(std::uint64_t offset, std::size_t count,
                                                  std::vector<std::byte>& /*scratch*/) const override
    {
        check_range(offset, count);
        if (count == 0) {
            return {};
        }
        return {data_ + offset, count};
    }

    [[nodiscard]] bool is_memory_mapped() const noexcept override { return true; }

private:
#if defined(_WIN32)
    void map()
    {
        HANDLE file = ::CreateFileW(path().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            throw_os_error(last_os_error(), "cannot open file", path());
        }
        const HandleGuard file_guard(file);

        LARGE_INTEGER file_size{};
        if (::GetFileSizeEx(file, &file_size) == 0) {
            throw_os_error(last_os_error(), "cannot determine size of", path());
        }
        size_ = static_cast<std::uint64_t>(file_size.QuadPart);
        if (size_ == 0) {
            return; // empty files cannot be mapped; nothing to read anyway
        }
        check_addressable(size_, path());

        HANDLE mapping = ::CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (mapping == nullptr) {
            throw_os_error(last_os_error(), "cannot create file mapping for", path());
        }
        const HandleGuard mapping_guard(mapping);

        void* view = ::MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
        if (view == nullptr) {
            throw_os_error(last_os_error(), "cannot map view of", path());
        }
        data_ = static_cast<const std::byte*>(view);
        // The view keeps the mapping and the file alive; both handles close here.
    }

    void unmap() noexcept
    {
        if (data_ != nullptr) {
            ::UnmapViewOfFile(data_);
            data_ = nullptr;
        }
    }
#else
    void map()
    {
        const int fd = ::open(path().c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            throw_os_error(last_os_error(), "cannot open file", path());
        }
        struct FdGuard
        {
            int fd;
            ~FdGuard() { ::close(fd); }
        } const fd_guard{fd};

        struct stat st{};
        if (::fstat(fd, &st) != 0) {
            throw_os_error(last_os_error(), "cannot determine size of", path());
        }
        if (!S_ISREG(st.st_mode)) {
            throw Error(std::make_error_code(std::errc::invalid_argument),
                        std::format("'{}' is not a regular file", path_to_utf8(path())));
        }
        size_ = static_cast<std::uint64_t>(st.st_size);
        if (size_ == 0) {
            return;
        }
        check_addressable(size_, path());

        void* addr = ::mmap(nullptr, static_cast<std::size_t>(size_), PROT_READ, MAP_PRIVATE, fd, 0);
        if (addr == MAP_FAILED) {
            throw_os_error(last_os_error(), "cannot memory-map", path());
        }
        data_ = static_cast<const std::byte*>(addr);
        // The mapping stays valid after the descriptor is closed.
    }

    void unmap() noexcept
    {
        if (data_ != nullptr) {
            ::munmap(const_cast<std::byte*>(data_), static_cast<std::size_t>(size_));
            data_ = nullptr;
        }
    }
#endif

    const std::byte* data_ = nullptr;
    std::uint64_t size_ = 0;
};

} // namespace

std::unique_ptr<FileSource> open_mapped_file(const std::filesystem::path& path)
{
    return std::make_unique<MappedFile>(path);
}

#else // !MDF_HAVE_MMAP

std::unique_ptr<FileSource> open_mapped_file(const std::filesystem::path& path)
{
    throw Error(errc::unsupported_feature,
                std::format("memory-mapped files are not supported on this platform ('{}')", path_to_utf8(path)));
}

#endif

} // namespace mdf::detail
