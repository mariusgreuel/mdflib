//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Record access for one channel group: resolves the data blocks once and
// hands out records chunk by chunk. Sorted data groups are read in place
// (zero-copy where the data is memory-mapped and the chunk lies within one
// data block); records of unsorted data groups are gathered through the data
// group's UnsortedIndex.

#include "detail/data/data_stream.hpp"
#include "detail/data/unsorted_index.hpp"
#include "detail/model/model.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <stop_token>
#include <vector>

namespace mdf::detail {

class Diagnostics;
class FileSource;
struct FileImpl;

/// The records of an MDF 3 data group (no block structure): all channel
/// groups' records, clipped to the end of the file (logged).
[[nodiscard]] DataStream OpenRawData(const FileSource& source, const model::DataGroup& dg,
                                     const Diagnostics& diagnostics);

/// Not thread-safe (keeps a read position); create one per thread.
class GroupReader
{
public:
    GroupReader() = default;
    /// For unsorted data groups the record index is built on first use
    /// (cancellable). Throws errc::UnsupportedFeature for data storage that is
    /// not supported (column storage, custom compression).
    GroupReader(const FileImpl& file, const model::DataGroup& dg, const model::ChannelGroup& cg,
                const Diagnostics& diagnostics, const std::stop_token& stop);

    /// Number of records available: cg_cycle_count, limited to the records
    /// actually present in the data blocks (a shortfall is logged).
    [[nodiscard]] std::uint64_t SampleCount() const noexcept { return m_sampleCount; }
    [[nodiscard]] std::size_t RecordSize() const noexcept { return m_recordSize; }

    /// Clips [first, first + count) to the available samples.
    [[nodiscard]] std::uint64_t ClipCount(std::uint64_t first, std::uint64_t count) const noexcept
    {
        return first >= m_sampleCount ? 0 : std::min(count, m_sampleCount - first);
    }

    /// Calls visit(first_index, records, record_count) for consecutive chunks
    /// of at most `chunk` records covering [first, first + count) (clipped).
    /// `records` holds record_count * RecordSize() bytes.
    template <typename Visit>
    void ForEachChunk(std::uint64_t first, std::uint64_t count, std::size_t chunk, const std::stop_token& stop,
                      Visit&& visit) const;

    /// Reads `count` records starting at `first` (must be within range).
    [[nodiscard]] std::span<const std::byte> Records(std::uint64_t first, std::size_t count, ViewBuffer& scratch) const;

private:
    static void CheckCancelled(const std::stop_token& stop);

    DataStream m_data; ///< sorted data groups
    std::shared_ptr<const UnsortedIndex> m_index;
    std::size_t m_group = 0;
    mutable UnsortedIndex::Cursor m_cursor;
    std::size_t m_recordSize = 0;
    std::uint64_t m_sampleCount = 0;
};

/// VLSD values of one channel: an SD stream of (UINT32 length, bytes), or the
/// VL records of a VLSD channel group in an unsorted data group.
class SignalData
{
public:
    SignalData(const FileImpl& file, const model::DataGroup& dg, const model::Channel& ch,
               const Diagnostics& diagnostics, const std::stop_token& stop);

    /// Value of sample `sample`, stored at `offset` (the offset in the record;
    /// unused for VLSD channel groups, whose n-th record belongs to sample n).
    /// Throws errc::FormatError if the value is outside the signal data.
    [[nodiscard]] std::span<const std::byte> Value(std::uint64_t offset, std::uint64_t sample,
                                                   ViewBuffer& scratch) const;

private:
    DataStream m_data;
    std::shared_ptr<const UnsortedIndex> m_index;
    std::size_t m_group = 0;
    mutable UnsortedIndex::Cursor m_cursor;
};

template <typename Visit>
void GroupReader::ForEachChunk(std::uint64_t first, std::uint64_t count, std::size_t chunk, const std::stop_token& stop,
                               Visit&& visit) const
{
    const std::uint64_t n_total = ClipCount(first, count);
    const std::size_t per_chunk = std::max<std::size_t>(chunk, 1U);
    ViewBuffer scratch;
    for (std::uint64_t done = 0; done < n_total;) {
        CheckCancelled(stop);
        const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(per_chunk, n_total - done));
        visit(first + done, Records(first + done, n, scratch), n);
        done += n;
    }
}

} // namespace mdf::detail
