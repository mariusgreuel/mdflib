#include "detail/mdf4/block.hpp"

#include "detail/io/file_source.hpp"
#include "detail/util/endian.hpp"

#include <mdf/error.hpp>

#include <format>

namespace mdf::detail::mdf4 {

Block Block::read(const FileSource& source, std::uint64_t offset)
{
    const std::uint64_t file_size = source.size();
    if (offset > file_size || file_size - offset < block_header_size) {
        throw Error(errc::invalid_link, std::format("link 0x{:X} points outside the file", offset), offset);
    }

    std::vector<std::byte> scratch;
    const auto header = source.view(offset, block_header_size, scratch);
    if (header[0] != std::byte{'#'} || header[1] != std::byte{'#'}) {
        throw Error(errc::invalid_link, std::format("link 0x{:X} does not point to a block", offset), offset);
    }

    Block block;
    block.id_[0] = static_cast<char>(header[2]);
    block.id_[1] = static_cast<char>(header[3]);
    block.offset_ = offset;
    block.length_ = load_le<std::uint64_t>(header.data() + 8);
    const std::uint64_t link_count = load_le<std::uint64_t>(header.data() + 16);

    if (block.length_ < block_header_size || link_count > (block.length_ - block_header_size) / 8U) {
        throw Error(errc::format_error,
                    std::format("##{} block has inconsistent length {} / link count {}", block.type(), block.length_,
                                link_count),
                    offset);
    }
    if (block.length_ > file_size - offset) {
        throw Error(errc::truncated_file,
                    std::format("##{} block of {} bytes extends beyond the end of the file", block.type(),
                                block.length_),
                    offset);
    }

    const auto total = static_cast<std::size_t>(block.length_);
    const auto bytes = source.view(offset, total, block.storage_);
    ByteReader r(bytes.subspan(block_header_size), offset + block_header_size);
    block.links_.resize(static_cast<std::size_t>(link_count));
    for (auto& link : block.links_) {
        link = r.u64();
    }
    block.data_ = bytes.subspan(block_header_size + 8U * block.links_.size());
    return block;
}

} // namespace mdf::detail::mdf4
