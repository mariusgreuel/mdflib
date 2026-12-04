//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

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

SpoolFile::~SpoolFile()
{
    if (m_sink.IsOpen()) {
        try {
            m_sink.Close();
        } catch (...) { // NOLINT(bugprone-empty-catch): the file is removed anyway
        }
    }
    std::error_code ec;
    std::filesystem::remove(m_sink.Path(), ec);
}

void SpoolFile::CopyTo(FileSink& target)
{
    if (m_sink.IsOpen()) {
        m_sink.Close();
    }
    errno = 0;
    std::ifstream in(m_sink.Path(), std::ios::in | std::ios::binary);
    if (!in.is_open()) {
        throw Error(StreamError(errno), std::format("cannot open temporary file '{}'", PathToUtf8(m_sink.Path())));
    }
    std::vector<std::byte> chunk(std::size_t{1} << 20U);
    for (std::uint64_t left = m_sink.Position(); left != 0;) {
        const auto n = NarrowCast<std::size_t>(std::min<std::uint64_t>(left, chunk.size()));
        errno = 0;
        in.read(reinterpret_cast<char*>(chunk.data()), static_cast<std::streamsize>(n));
        if (static_cast<std::size_t>(in.gcount()) != n) {
            throw Error(StreamError(errno), std::format("reading temporary file '{}' failed", PathToUtf8(m_sink.Path())));
        }
        target.Write(std::span(chunk.data(), n));
        left -= n;
    }
}

} // namespace mdf::detail
