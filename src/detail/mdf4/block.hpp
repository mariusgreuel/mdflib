//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Generic MDF 4 block access: every block (except the ID block) starts with
//   CHAR[4] id ("##XX"), BYTE[4] reserved, UINT64 length, UINT64 link_count,
// followed by link_count LINKs (UINT64 file offsets, 0 = NIL) and the data
// section.

#include "detail/util/byte_reader.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace mdf::detail {
class FileSource;
}

namespace mdf::detail::mdf4 {

inline constexpr std::size_t block_header_size = 24;

class Block
{
public:
    Block() = default;
    Block(const Block&) = delete;
    Block& operator=(const Block&) = delete;
    Block(Block&&) noexcept = default; // vector move keeps the buffer, so m_data stays valid
    Block& operator=(Block&&) noexcept = default;

    /// Reads and validates the block at `offset`. Throws mdf::Error:
    ///  - errc::InvalidLink   offset is outside the file or does not point to a block
    ///  - errc::FormatError   inconsistent length / link count
    ///  - errc::TruncatedFile block extends beyond the end of the file
    [[nodiscard]] static Block Read(const FileSource& source, std::uint64_t offset);

    /// Like Read(), but loads only the header and links; Data() is empty. Used
    /// for data blocks (DT, SD, ...) whose data section may be gigabytes.
    [[nodiscard]] static Block ReadHeader(const FileSource& source, std::uint64_t offset);

    /// Two-character block type, e.g. "CN".
    [[nodiscard]] std::string_view Type() const noexcept { return {m_id, 2}; }
    [[nodiscard]] std::uint64_t Offset() const noexcept { return m_offset; }
    [[nodiscard]] std::uint64_t Length() const noexcept { return m_length; }

    [[nodiscard]] std::size_t LinkCount() const noexcept { return m_links.size(); }
    /// Link i, or 0 (NIL) if the block has fewer links.
    [[nodiscard]] std::uint64_t Link(std::size_t i) const noexcept { return i < m_links.size() ? m_links[i] : 0; }

    [[nodiscard]] std::span<const std::byte> Data() const noexcept { return m_data; }
    [[nodiscard]] std::uint64_t DataOffset() const noexcept
    {
        return m_offset + block_header_size + 8U * m_links.size();
    }
    /// Size of the data section (also valid after ReadHeader()).
    [[nodiscard]] std::uint64_t DataSize() const noexcept { return m_length - block_header_size - 8U * m_links.size(); }
    [[nodiscard]] ByteReader DataReader() const noexcept { return ByteReader(m_data, DataOffset()); }

private:
    [[nodiscard]] static Block ReadImpl(const FileSource& source, std::uint64_t offset, bool with_data);

    char m_id[2] = {};
    std::uint64_t m_offset = 0;
    std::uint64_t m_length = 0;
    std::vector<std::uint64_t> m_links;
    std::span<const std::byte> m_data;
    std::vector<std::byte> m_storage; // only used if the source is not memory-mapped
};

} // namespace mdf::detail::mdf4
