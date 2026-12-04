//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <mdf/types.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace mdf::detail {

class Diagnostics;

/// Random-access, read-only byte source for an MDF file.
///
/// All member functions are safe to call concurrently. Out-of-range access
/// throws mdf::Error(errc::TruncatedFile); OS failures throw mdf::Error with
/// the OS error code.
class FileSource
{
public:
    virtual ~FileSource() = default;

    FileSource(const FileSource&) = delete;
    FileSource& operator=(const FileSource&) = delete;

    [[nodiscard]] virtual std::uint64_t Size() const noexcept = 0;

    /// Copies exactly dst.size() bytes starting at `offset` into dst.
    virtual void Read(std::uint64_t offset, std::span<std::byte> dst) const = 0;

    /// Returns a view of `size` bytes at `offset`. Memory-mapped sources return
    /// a view into the mapping (valid as long as the source lives); others read
    /// into `scratch` (resized as needed) and return a view of it.
    [[nodiscard]] virtual std::span<const std::byte> View(std::uint64_t offset, std::size_t size,
                                                          std::vector<std::byte>& scratch) const = 0;

    /// True if View() is zero-copy.
    [[nodiscard]] virtual bool IsMemoryMapped() const noexcept = 0;

    [[nodiscard]] const std::filesystem::path& Path() const noexcept { return m_path; }

protected:
    explicit FileSource(std::filesystem::path path) : m_path(std::move(path)) {}

    /// Throws errc::TruncatedFile unless [offset, offset + count) lies within Size().
    void CheckRange(std::uint64_t offset, std::uint64_t count) const;

private:
    std::filesystem::path m_path;
};

/// Opens a file for reading according to `mode`. In automatic mode, memory
/// mapping is used on 64-bit platforms; if mapping fails, falls back to
/// buffered I/O and reports the reason via `diagnostics`.
[[nodiscard]] std::unique_ptr<FileSource> OpenFileSource(const std::filesystem::path& path, IoMode mode,
                                                         const Diagnostics& diagnostics);

/// True if this build supports memory-mapped files.
[[nodiscard]] bool MemoryMappingSupported() noexcept;

/// Memory-maps the whole file. Throws on failure (including when mapping is
/// unsupported on this platform).
[[nodiscard]] std::unique_ptr<FileSource> OpenMappedFile(const std::filesystem::path& path);

/// Opens the file with buffered std::ifstream I/O.
[[nodiscard]] std::unique_ptr<FileSource> OpenBufferedFile(const std::filesystem::path& path);

/// A source over an in-memory buffer (zero-copy views). Used for tests and
/// for data that is already in memory.
[[nodiscard]] std::unique_ptr<FileSource> MakeMemorySource(std::vector<std::byte> data,
                                                           std::filesystem::path name = "<memory>");

} // namespace mdf::detail
