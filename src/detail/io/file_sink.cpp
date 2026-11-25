#include "detail/io/file_sink.hpp"

#include <mdf/error.hpp>

#include "detail/util/narrow.hpp"
#include "detail/util/path.hpp"

#include <algorithm>
#include <cerrno>
#include <format>
#include <limits>

namespace mdf::detail {

namespace {

/// See buffered_file.cpp: the C runtime sets errno on stream failures on all
/// supported platforms; without it, report errc::IoError.
std::error_code StreamError(int saved_errno) noexcept
{
    if (saved_errno != 0) {
        return {saved_errno, std::generic_category()};
    }
    return errc::IoError;
}

} // namespace

FileSink::FileSink(std::filesystem::path path) : m_path(std::move(path)), m_buffer(std::size_t{1} << 20U)
{
    m_stream.rdbuf()->pubsetbuf(m_buffer.data(), static_cast<std::streamsize>(m_buffer.size()));
    errno = 0;
    m_stream.open(m_path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!m_stream.is_open()) {
        throw Error(StreamError(errno), std::format("cannot create file '{}'", PathToUtf8(m_path)));
    }
}

void FileSink::Check(const char* what)
{
    if (!m_stream) {
        const int saved = errno;
        throw Error(StreamError(saved), std::format("{} '{}' failed", what, PathToUtf8(m_path)), m_size);
    }
}

void FileSink::Write(std::span<const std::byte> data)
{
    errno = 0;
    constexpr std::size_t max_chunk = std::size_t{1} << 30U;
    for (std::size_t done = 0; done < data.size();) {
        const std::size_t n = std::min(data.size() - done, max_chunk);
        m_stream.write(reinterpret_cast<const char*>(data.data() + done), static_cast<std::streamsize>(n));
        done += n;
    }
    Check("writing");
    m_size += data.size();
}

void FileSink::Align8()
{
    static constexpr std::byte zeros[8]{};
    const auto pad = NarrowCast<std::size_t>((8U - m_size % 8U) % 8U);
    Write(std::span(zeros, pad));
}

void FileSink::Patch(std::uint64_t offset, std::span<const std::byte> data)
{
    errno = 0;
    m_stream.seekp(static_cast<std::streamoff>(offset));
    m_stream.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    m_stream.seekp(static_cast<std::streamoff>(m_size));
    Check("writing");
}

void FileSink::Close()
{
    errno = 0;
    m_stream.flush();
    Check("writing");
    m_stream.close();
    Check("closing");
}

} // namespace mdf::detail
