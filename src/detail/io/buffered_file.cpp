//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// Buffered FileSource using only the C++ standard library (portable fallback
// when memory mapping is unavailable or not wanted).

#include <mdf/error.hpp>

#include "detail/io/file_source.hpp"
#include "detail/util/path.hpp"

#include <algorithm>
#include <cerrno>
#include <format>
#include <fstream>
#include <ios>
#include <limits>
#include <mutex>
#include <system_error>

namespace mdf::detail {

namespace {

/// The standard streams expose no error code. The C library underneath does
/// set errno on open failure on all supported platforms, so capture it if
/// present; otherwise report a generic mdf::errc::IoError (never invent one).
std::error_code StreamError(int saved_errno) noexcept
{
    if (saved_errno != 0) {
        return {saved_errno, std::generic_category()};
    }
    return errc::IoError;
}

class BufferedFile final : public FileSource
{
public:
    explicit BufferedFile(const std::filesystem::path& path) : FileSource(path)
    {
        std::error_code ec;
        const auto status = std::filesystem::status(path, ec);
        if (!ec && std::filesystem::exists(status) && !std::filesystem::is_regular_file(status)) {
            throw Error(std::make_error_code(std::errc::invalid_argument),
                        std::format("'{}' is not a regular file", PathToUtf8(path)));
        }

        errno = 0;
        m_stream.open(path, std::ios::in | std::ios::binary);
        if (!m_stream.is_open()) {
            throw Error(StreamError(errno), std::format("cannot open file '{}'", PathToUtf8(path)));
        }

        m_stream.seekg(0, std::ios::end);
        const std::streamoff end = m_stream.tellg();
        if (!m_stream || end < 0) {
            throw Error(errc::IoError, std::format("cannot determine size of '{}'", PathToUtf8(path)));
        }
        m_size = static_cast<std::uint64_t>(end);
    }

    [[nodiscard]] std::uint64_t Size() const noexcept override { return m_size; }

    void Read(std::uint64_t offset, std::span<std::byte> dst) const override
    {
        CheckRange(offset, dst.size());
        if (dst.empty()) {
            return;
        }
        if (offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max())) {
            throw Error(errc::UnsupportedFeature, "file offset not representable by std::streamoff", offset);
        }

        const std::scoped_lock lock(m_mutex);
        m_stream.clear();
        m_stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);

        // Read in chunks that are guaranteed to fit std::streamsize.
        constexpr std::size_t max_chunk = std::size_t{1} << 30U;
        std::size_t done = 0;
        while (m_stream && done < dst.size()) {
            const std::size_t chunk = std::min(dst.size() - done, max_chunk);
            m_stream.read(reinterpret_cast<char*>(dst.data() + done), static_cast<std::streamsize>(chunk));
            done += static_cast<std::size_t>(m_stream.gcount());
        }
        if (done != dst.size()) {
            // The file shrank after opening, or the read failed.
            throw Error(errc::IoError, std::format("read of {} bytes from '{}' failed", dst.size(), PathToUtf8(Path())),
                        offset);
        }
    }

    [[nodiscard]] std::span<const std::byte> View(std::uint64_t offset, std::size_t count,
                                                  std::vector<std::byte>& scratch) const override
    {
        scratch.resize(count);
        Read(offset, scratch);
        return scratch;
    }

    [[nodiscard]] bool IsMemoryMapped() const noexcept override { return false; }

private:
    mutable std::mutex m_mutex;
    mutable std::ifstream m_stream;
    std::uint64_t m_size = 0;
};

} // namespace

std::unique_ptr<FileSource> OpenBufferedFile(const std::filesystem::path& path)
{
    return std::make_unique<BufferedFile>(path);
}

} // namespace mdf::detail
