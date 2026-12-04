//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/io/file_source.hpp"

#include <mdf/error.hpp>

#include "detail/diagnostics.hpp"
#include "detail/util/path.hpp"

#include <cstring>
#include <format>

namespace mdf::detail {

void FileSource::CheckRange(std::uint64_t offset, std::uint64_t count) const
{
    const std::uint64_t file_size = Size();
    if (offset > file_size || count > file_size - offset) {
        throw Error(errc::TruncatedFile,
                    std::format("read of {} bytes beyond end of '{}' (size {})", count, PathToUtf8(m_path), file_size),
                    offset);
    }
}

namespace {

class MemorySource final : public FileSource
{
public:
    MemorySource(std::vector<std::byte> data, std::filesystem::path name)
        : FileSource(std::move(name)), m_data(std::move(data))
    {}

    [[nodiscard]] std::uint64_t Size() const noexcept override { return m_data.size(); }

    void Read(std::uint64_t offset, std::span<std::byte> dst) const override
    {
        CheckRange(offset, dst.size());
        if (!dst.empty()) {
            std::memcpy(dst.data(), m_data.data() + offset, dst.size());
        }
    }

    [[nodiscard]] std::span<const std::byte> View(std::uint64_t offset, std::size_t count,
                                                  std::vector<std::byte>& /*scratch*/) const override
    {
        CheckRange(offset, count);
        return std::span<const std::byte>(m_data).subspan(static_cast<std::size_t>(offset), count);
    }

    [[nodiscard]] bool IsMemoryMapped() const noexcept override { return true; }

private:
    std::vector<std::byte> m_data;
};

} // namespace

std::unique_ptr<FileSource> MakeMemorySource(std::vector<std::byte> data, std::filesystem::path name)
{
    return std::make_unique<MemorySource>(std::move(data), std::move(name));
}

std::unique_ptr<FileSource> OpenFileSource(const std::filesystem::path& path, IoMode mode,
                                           const Diagnostics& diagnostics)
{
    switch (mode) {
    case IoMode::MemoryMapped:
        return OpenMappedFile(path);
    case IoMode::Buffered:
        return OpenBufferedFile(path);
    case IoMode::Automatic:
        break;
    }

    // 32-bit address spaces are too small to map large measurement files.
    if constexpr (sizeof(void*) >= 8) {
        if (MemoryMappingSupported()) {
            try {
                return OpenMappedFile(path);
            } catch (const Error& e) {
                diagnostics.Info({}, "memory mapping failed, using buffered I/O: {}", e.what());
            }
        }
    }
    return OpenBufferedFile(path);
}

} // namespace mdf::detail
