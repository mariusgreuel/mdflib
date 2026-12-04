//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Sequential output file with support for patching earlier bytes (links and
// headers that become known only later).

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <vector>

namespace mdf::detail {

class FileSink
{
public:
    /// Creates or truncates the file. Throws mdf::Error with the OS error code.
    explicit FileSink(std::filesystem::path path);

    FileSink(const FileSink&) = delete;
    FileSink& operator=(const FileSink&) = delete;

    /// Current end of the file, i.e. the offset of the next appended byte.
    [[nodiscard]] std::uint64_t Position() const noexcept { return m_size; }
    [[nodiscard]] const std::filesystem::path& Path() const noexcept { return m_path; }

    void Write(std::span<const std::byte> data);
    /// Appends zero bytes up to the next multiple of 8 (MDF 4 block alignment).
    void Align8();
    /// Overwrites already written bytes at `offset`.
    void Patch(std::uint64_t offset, std::span<const std::byte> data);
    /// Flushes and closes; throws on failure. Further writes are invalid.
    void Close();
    [[nodiscard]] bool IsOpen() const noexcept { return m_stream.is_open(); }

private:
    void Check(const char* what);

    std::filesystem::path m_path;
    std::vector<char> m_buffer;
    std::ofstream m_stream;
    std::uint64_t m_size = 0;
};

/// Temporary file that collects data to be copied into a FileSink later.
/// The file is removed by the destructor.
class SpoolFile
{
public:
    explicit SpoolFile(std::filesystem::path path) : m_sink(std::move(path)) {}
    SpoolFile(const SpoolFile&) = delete;
    SpoolFile& operator=(const SpoolFile&) = delete;
    ~SpoolFile();

    void Write(std::span<const std::byte> data) { m_sink.Write(data); }
    [[nodiscard]] std::uint64_t Size() const noexcept { return m_sink.Position(); }
    /// Appends the whole content to `target` (closes the spool file first).
    void CopyTo(FileSink& target);

private:
    FileSink m_sink;
};

} // namespace mdf::detail
