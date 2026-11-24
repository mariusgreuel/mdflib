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
    Block(Block&&) noexcept = default; // vector move keeps the buffer, so data_ stays valid
    Block& operator=(Block&&) noexcept = default;

    /// Reads and validates the block at `offset`. Throws mdf::Error:
    ///  - errc::invalid_link   offset is outside the file or does not point to a block
    ///  - errc::format_error   inconsistent length / link count
    ///  - errc::truncated_file block extends beyond the end of the file
    [[nodiscard]] static Block read(const FileSource& source, std::uint64_t offset);

    /// Two-character block type, e.g. "CN".
    [[nodiscard]] std::string_view type() const noexcept { return {id_, 2}; }
    [[nodiscard]] std::uint64_t offset() const noexcept { return offset_; }
    [[nodiscard]] std::uint64_t length() const noexcept { return length_; }

    [[nodiscard]] std::size_t link_count() const noexcept { return links_.size(); }
    /// Link i, or 0 (NIL) if the block has fewer links.
    [[nodiscard]] std::uint64_t link(std::size_t i) const noexcept { return i < links_.size() ? links_[i] : 0; }

    [[nodiscard]] std::span<const std::byte> data() const noexcept { return data_; }
    [[nodiscard]] std::uint64_t data_offset() const noexcept
    {
        return offset_ + block_header_size + 8U * links_.size();
    }
    [[nodiscard]] ByteReader data_reader() const noexcept { return ByteReader(data_, data_offset()); }

private:
    char id_[2] = {};
    std::uint64_t offset_ = 0;
    std::uint64_t length_ = 0;
    std::vector<std::uint64_t> links_;
    std::span<const std::byte> data_;
    std::vector<std::byte> storage_; // only used if the source is not memory-mapped
};

} // namespace mdf::detail::mdf4
