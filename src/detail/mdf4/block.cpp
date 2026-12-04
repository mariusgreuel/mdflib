//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/mdf4/block.hpp"

#include <mdf/error.hpp>

#include "detail/io/file_source.hpp"
#include "detail/util/endian.hpp"

#include <format>

namespace mdf::detail::mdf4 {

Block Block::Read(const FileSource& source, std::uint64_t offset)
{
    return ReadImpl(source, offset, true);
}

Block Block::ReadHeader(const FileSource& source, std::uint64_t offset)
{
    return ReadImpl(source, offset, false);
}

Block Block::ReadImpl(const FileSource& source, std::uint64_t offset, bool with_data)
{
    const std::uint64_t file_size = source.Size();
    if (offset > file_size || file_size - offset < block_header_size) {
        throw Error(errc::InvalidLink, std::format("link 0x{:X} points outside the file", offset), offset);
    }

    std::vector<std::byte> scratch;
    const auto header = source.View(offset, block_header_size, scratch);
    if (header[0] != std::byte{'#'} || header[1] != std::byte{'#'}) {
        throw Error(errc::InvalidLink, std::format("link 0x{:X} does not point to a block", offset), offset);
    }

    Block block;
    block.m_id[0] = static_cast<char>(header[2]);
    block.m_id[1] = static_cast<char>(header[3]);
    block.m_offset = offset;
    block.m_length = LoadLe<std::uint64_t>(header.data() + 8);
    const std::uint64_t link_count = LoadLe<std::uint64_t>(header.data() + 16);

    if (block.m_length < block_header_size || link_count > (block.m_length - block_header_size) / 8U) {
        throw Error(errc::FormatError,
                    std::format("##{} block has inconsistent length {} / link count {}", block.Type(), block.m_length,
                                link_count),
                    offset);
    }
    if (block.m_length > file_size - offset) {
        throw Error(
            errc::TruncatedFile,
            std::format("##{} block of {} bytes extends beyond the end of the file", block.Type(), block.m_length),
            offset);
    }

    const std::size_t links_size = static_cast<std::size_t>(link_count) * 8U;
    const std::size_t total = with_data ? static_cast<std::size_t>(block.m_length) : block_header_size + links_size;
    const auto bytes = source.View(offset, total, block.m_storage);
    ByteReader r(bytes.subspan(block_header_size, links_size), offset + block_header_size);
    block.m_links.resize(static_cast<std::size_t>(link_count));
    for (auto& link : block.m_links) {
        link = r.U64();
    }
    if (with_data) {
        block.m_data = bytes.subspan(block_header_size + links_size);
    }
    return block;
}

} // namespace mdf::detail::mdf4
