//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// Memory-mapped FileSource for Windows and POSIX.
//
// The whole file is mapped read-only. Pages are loaded on demand by the OS,
// so files larger than RAM work as long as they fit in the address space.
// Note: if another process truncates the file while it is mapped, accessing
// the vanished pages raises SIGBUS / an access violation; this is inherent to
// memory mapping. Use IoMode::Buffered for files that may shrink.

#include <mdf/error.hpp>

#include "detail/io/file_source.hpp"
#include "detail/util/path.hpp"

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

bool MemoryMappingSupported() noexcept
{
    return MDF_HAVE_MMAP != 0;
}

#if MDF_HAVE_MMAP

namespace {

[[noreturn]] void ThrowOsError(std::error_code ec, std::string_view what, const std::filesystem::path& path)
{
    throw Error(ec, std::format("{} '{}'", what, PathToUtf8(path)));
}

/// On 32-bit platforms a file may be larger than the address space.
void CheckAddressable([[maybe_unused]] std::uint64_t size, [[maybe_unused]] const std::filesystem::path& path)
{
    if constexpr (sizeof(std::size_t) < sizeof(std::uint64_t)) {
        if (size > std::numeric_limits<std::size_t>::max()) {
            throw Error(errc::UnsupportedFeature, std::format("file '{}' exceeds the address space", PathToUtf8(path)));
        }
    }
}

#if defined(_WIN32)

std::error_code LastOsError() noexcept
{
    return {static_cast<int>(::GetLastError()), std::system_category()};
}

/// Closes a Win32 handle on scope exit.
class HandleGuard
{
public:
    explicit HandleGuard(HANDLE h) noexcept : m_handle(h) {}
    ~HandleGuard()
    {
        if (m_handle != nullptr && m_handle != INVALID_HANDLE_VALUE) {
            ::CloseHandle(m_handle);
        }
    }
    HandleGuard(const HandleGuard&) = delete;
    HandleGuard& operator=(const HandleGuard&) = delete;

private:
    HANDLE m_handle;
};

#else

std::error_code LastOsError() noexcept
{
    return {errno, std::system_category()};
}

#endif

class MappedFile final : public FileSource
{
public:
    explicit MappedFile(const std::filesystem::path& path) : FileSource(path) { Map(); }

    ~MappedFile() override { Unmap(); }

    [[nodiscard]] std::uint64_t Size() const noexcept override { return m_size; }

    void Read(std::uint64_t offset, std::span<std::byte> dst) const override
    {
        CheckRange(offset, dst.size());
        if (!dst.empty()) {
            std::memcpy(dst.data(), m_data + offset, dst.size());
        }
    }

    [[nodiscard]] std::span<const std::byte> View(std::uint64_t offset, std::size_t count,
                                                  std::vector<std::byte>& /*scratch*/) const override
    {
        CheckRange(offset, count);
        if (count == 0) {
            return {};
        }
        return {m_data + offset, count};
    }

    [[nodiscard]] bool IsMemoryMapped() const noexcept override { return true; }

private:
#if defined(_WIN32)
    void Map()
    {
        HANDLE file = ::CreateFileW(Path().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            ThrowOsError(LastOsError(), "cannot open file", Path());
        }
        const HandleGuard file_guard(file);

        LARGE_INTEGER file_size{};
        if (::GetFileSizeEx(file, &file_size) == 0) {
            ThrowOsError(LastOsError(), "cannot determine size of", Path());
        }
        m_size = static_cast<std::uint64_t>(file_size.QuadPart);
        if (m_size == 0) {
            return; // empty files cannot be mapped; nothing to read anyway
        }
        CheckAddressable(m_size, Path());

        HANDLE mapping = ::CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (mapping == nullptr) {
            ThrowOsError(LastOsError(), "cannot create file mapping for", Path());
        }
        const HandleGuard mapping_guard(mapping);

        void* view = ::MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
        if (view == nullptr) {
            ThrowOsError(LastOsError(), "cannot map view of", Path());
        }
        m_data = static_cast<const std::byte*>(view);
        // The view keeps the mapping and the file alive; both handles close here.
    }

    void Unmap() noexcept
    {
        if (m_data != nullptr) {
            ::UnmapViewOfFile(m_data);
            m_data = nullptr;
        }
    }
#else
    void Map()
    {
        const int fd = ::open(Path().c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            ThrowOsError(LastOsError(), "cannot open file", Path());
        }
        struct FdGuard
        {
            int fd;
            ~FdGuard() { ::close(fd); }
        } const fd_guard{fd};

        struct stat st{};
        if (::fstat(fd, &st) != 0) {
            ThrowOsError(LastOsError(), "cannot determine size of", Path());
        }
        if (!S_ISREG(st.st_mode)) {
            throw Error(std::make_error_code(std::errc::invalid_argument),
                        std::format("'{}' is not a regular file", PathToUtf8(Path())));
        }
        m_size = static_cast<std::uint64_t>(st.st_size);
        if (m_size == 0) {
            return;
        }
        CheckAddressable(m_size, Path());

        void* addr = ::mmap(nullptr, static_cast<std::size_t>(m_size), PROT_READ, MAP_PRIVATE, fd, 0);
        if (addr == MAP_FAILED) {
            ThrowOsError(LastOsError(), "cannot memory-map", Path());
        }
        m_data = static_cast<const std::byte*>(addr);
        // The mapping stays valid after the descriptor is closed.
    }

    void Unmap() noexcept
    {
        if (m_data != nullptr) {
            ::munmap(const_cast<std::byte*>(m_data), static_cast<std::size_t>(m_size));
            m_data = nullptr;
        }
    }
#endif

    const std::byte* m_data = nullptr;
    std::uint64_t m_size = 0;
};

} // namespace

std::unique_ptr<FileSource> OpenMappedFile(const std::filesystem::path& path)
{
    return std::make_unique<MappedFile>(path);
}

#else // !MDF_HAVE_MMAP

std::unique_ptr<FileSource> OpenMappedFile(const std::filesystem::path& path)
{
    throw Error(errc::UnsupportedFeature,
                std::format("memory-mapped files are not supported on this platform ('{}')", PathToUtf8(path)));
}

#endif

} // namespace mdf::detail
