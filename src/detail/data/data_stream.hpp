#pragma once

// Logical, contiguous view of the data section(s) behind a data link
// (cg/dg data or VLSD signal data): a single data block, or a list of data
// blocks (DLBLOCK chain). Offsets passed to Read/View are logical offsets
// into the concatenated data sections.

#include <cstddef>
#include <cstdint>
#include <span>
#include <stop_token>
#include <string_view>
#include <vector>

namespace mdf::detail {

class Diagnostics;
class FileSource;

class DataStream
{
public:
    struct Fragment
    {
        std::uint64_t fileOffset = 0;    ///< file position of the data section
        std::uint64_t size = 0;          ///< bytes in this fragment
        std::uint64_t logicalOffset = 0; ///< position within the stream
    };

    DataStream() = default;

    /// Resolves the block list behind `link`. `block_type` is the expected type
    /// of the data blocks ("DT" for records, "SD" for signal data). A NIL link
    /// yields an empty stream. Throws mdf::Error for invalid structure and
    /// errc::UnsupportedFeature for compressed (DZ/HL) or column-oriented data.
    [[nodiscard]] static DataStream Open(const FileSource& source, std::uint64_t link, std::string_view block_type,
                                         const Diagnostics& diagnostics, const std::stop_token& stop);

    [[nodiscard]] std::uint64_t Size() const noexcept { return m_size; }
    [[nodiscard]] std::span<const Fragment> Fragments() const noexcept { return m_fragments; }

    /// Copies dst.size() bytes from logical `offset`. Throws errc::TruncatedFile
    /// if the range exceeds Size().
    void Read(std::uint64_t offset, std::span<std::byte> dst) const;

    /// Returns `size` bytes at logical `offset`: zero-copy if the range lies in
    /// one fragment of a memory-mapped source, otherwise copied into `scratch`.
    [[nodiscard]] std::span<const std::byte> View(std::uint64_t offset, std::size_t size,
                                                  std::vector<std::byte>& scratch) const;

private:
    [[nodiscard]] std::size_t FindFragment(std::uint64_t offset) const noexcept;
    void CheckRange(std::uint64_t offset, std::uint64_t size) const;

    const FileSource* m_source = nullptr;
    std::vector<Fragment> m_fragments;
    std::uint64_t m_size = 0;
};

} // namespace mdf::detail
