//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Logical, contiguous view of the data section(s) behind a data link
// (cg/dg data or VLSD signal data): a single data block, a DZ block, or a
// list of data blocks (DLBLOCK chain, optionally preceded by an HLBLOCK for
// compressed lists). Offsets passed to Read/View are logical offsets into the
// concatenated, uncompressed data sections.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <stop_token>
#include <string_view>
#include <vector>

namespace mdf::detail {

class BlockCache;
class Diagnostics;
class FileSource;

/// Storage behind a DataStream::View result that is not a view into the file
/// mapping: a copy, or a pinned decompressed block.
struct ViewBuffer
{
    std::vector<std::byte> bytes;
    std::shared_ptr<const std::vector<std::byte>> pin;
};

class DataStream
{
public:
    struct Fragment
    {
        std::uint64_t fileOffset = 0;    ///< file position of the data (dz_data if compressed)
        std::uint64_t size = 0;          ///< uncompressed bytes in this fragment
        std::uint64_t logicalOffset = 0; ///< position within the stream
        std::uint64_t compressedSize = 0;
        std::uint64_t blockOffset = 0; ///< DZ block position (cache key)
        std::uint32_t zipParameter = 0;
        std::uint8_t zipType = 0;
        bool compressed = false;
    };

    DataStream() = default;

    /// Resolves the block list behind `link`. `block_type` is the expected type
    /// of the data blocks ("DT" for records, "SD" for signal data); DZ blocks
    /// replacing that type are accepted. A NIL link yields an empty stream.
    /// Decompressed blocks are shared through `cache` (may be null).
    /// Throws mdf::Error for invalid structure and errc::UnsupportedFeature for
    /// unknown compression or column-oriented data.
    [[nodiscard]] static DataStream Open(const FileSource& source, std::uint64_t link, std::string_view block_type,
                                         BlockCache* cache, const Diagnostics& diagnostics,
                                         const std::stop_token& stop);

    /// A contiguous file region without block structure (MDF 3 data block).
    /// The caller ensures that the region lies within the file.
    [[nodiscard]] static DataStream OpenRaw(const FileSource& source, std::uint64_t offset, std::uint64_t size);

    [[nodiscard]] std::uint64_t Size() const noexcept { return m_size; }
    [[nodiscard]] std::span<const Fragment> Fragments() const noexcept { return m_fragments; }
    [[nodiscard]] bool IsCompressed() const noexcept { return m_compressed; }

    /// Copies dst.size() bytes from logical `offset`. Throws errc::TruncatedFile
    /// if the range exceeds Size(), errc::DecompressionError for corrupt data.
    void Read(std::uint64_t offset, std::span<std::byte> dst) const;

    /// Returns `size` bytes at logical `offset`. Zero-copy if the range lies in
    /// one fragment (a mapped data block or a cached decompressed block, pinned
    /// in `buffer`); otherwise the bytes are copied into `buffer`. The view is
    /// valid while `buffer` is unchanged.
    [[nodiscard]] std::span<const std::byte> View(std::uint64_t offset, std::size_t size, ViewBuffer& buffer) const;

private:
    [[nodiscard]] std::size_t FindFragment(std::uint64_t offset) const noexcept;
    void CheckRange(std::uint64_t offset, std::uint64_t size) const;
    [[nodiscard]] std::shared_ptr<const std::vector<std::byte>> Decompressed(const Fragment& f) const;

    const FileSource* m_source = nullptr;
    BlockCache* m_cache = nullptr;
    std::vector<Fragment> m_fragments;
    std::uint64_t m_size = 0;
    bool m_compressed = false;
};

} // namespace mdf::detail
