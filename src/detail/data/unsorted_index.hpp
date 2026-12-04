//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Access to the records of an unsorted data group (decision D22): several
// channel groups' records, each starting with a record ID, interleaved in one
// data stream. Fixed-length records have the size of their channel group;
// VL records (VLSD/VLSC channel groups, MDF 4) are record ID, UINT32 length,
// value.
//
// A one-time scan builds a sparse index per channel group: the stream
// position of every `stride`-th record. A range read starts at the nearest
// index entry and walks forward; no sorted copy is made. Memory: 8 bytes per
// `stride` records and channel group.

#include "detail/data/data_stream.hpp"
#include "detail/model/model.hpp"
#include "detail/util/narrow.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stop_token>
#include <unordered_map>
#include <vector>

namespace mdf::detail {

class Diagnostics;

/// Sequential reader over a DataStream through a buffered window.
class RecordWalker
{
public:
    RecordWalker(const DataStream& data, std::uint64_t position) noexcept : m_data(&data), m_pos(position) {}

    [[nodiscard]] std::uint64_t Position() const noexcept { return m_pos; }
    [[nodiscard]] std::uint64_t Remaining() const noexcept { return m_data->Size() - m_pos; }
    /// At least `n` bytes from the current position (n <= Remaining()); the
    /// span is valid until the next call.
    [[nodiscard]] std::span<const std::byte> Peek(std::size_t n);
    void Advance(std::uint64_t n) noexcept { m_pos += n; }
    /// Moves to `position`; the buffered window is kept.
    void Seek(std::uint64_t position) noexcept { m_pos = position; }

private:
    static constexpr std::size_t window_size = std::size_t{1} << 20U;

    const DataStream* m_data;
    std::uint64_t m_pos;
    std::uint64_t m_windowStart = 0;
    std::span<const std::byte> m_window;
    ViewBuffer m_buffer;
};

class UnsortedIndex
{
public:
    static constexpr std::uint64_t default_stride = 1024;

    /// Position of the next record of a channel group for sequential reads.
    struct Cursor
    {
        std::uint64_t index = std::numeric_limits<std::uint64_t>::max(); ///< record index at `position`
        std::uint64_t position = 0;
        std::optional<RecordWalker> walker; ///< keeps the buffered window between calls
    };

    /// Scans `data` (the data group's records). Stops at an unknown record ID
    /// or a truncated record (logged). Throws OperationCancelled.
    [[nodiscard]] static UnsortedIndex Build(DataStream data, const model::DataGroup& dg,
                                             const Diagnostics& diagnostics, const std::stop_token& stop,
                                             std::uint64_t stride = default_stride);

    /// Number of records of channel group `group` (index into dg.channelGroups).
    [[nodiscard]] std::uint64_t Count(std::size_t group) const noexcept { return m_groups[group].count; }
    [[nodiscard]] std::uint8_t RecordIdSize() const noexcept { return m_idSize; }

    /// Calls visit(record) for records [first, first + count) of `group`,
    /// with the record ID bytes included; for VL records the span holds record
    /// ID, length and value. Precondition: the range is within Count(group).
    /// `cursor` speeds up consecutive calls.
    template <typename Visit>
    void ForEach(std::size_t group, std::uint64_t first, std::uint64_t count, Cursor& cursor, Visit&& visit) const;

private:
    struct Group
    {
        std::uint64_t recordSize = 0; ///< total bytes of a fixed-length record; 0 for VL records
        std::uint64_t count = 0;
        std::vector<std::uint64_t> positions; ///< stream position of record k * stride
    };

    struct Record
    {
        std::size_t group;
        std::uint64_t size;
    };

    /// Identifies the record at the walker's position; nullopt at the end of
    /// the data. Sets `problem` for an unknown ID or a truncated record.
    [[nodiscard]] std::optional<Record> Identify(RecordWalker& walker, const char** problem) const;
    [[nodiscard]] std::size_t GroupOf(std::uint64_t record_id) const noexcept;

    DataStream m_data;
    std::uint8_t m_idSize = 0;
    std::uint64_t m_stride = default_stride;
    std::vector<Group> m_groups;
    std::vector<std::size_t> m_smallIds; ///< group index by record ID < 256 (npos if unused)
    std::unordered_map<std::uint64_t, std::size_t> m_largeIds;
};

template <typename Visit>
void UnsortedIndex::ForEach(std::size_t group, std::uint64_t first, std::uint64_t count, Cursor& cursor,
                            Visit&& visit) const
{
    if (count == 0) {
        return;
    }
    const auto& g = m_groups[group];
    std::uint64_t index = 0;
    std::uint64_t position = 0;
    const std::uint64_t entry = first / m_stride;
    if (cursor.index <= first && cursor.index >= entry * m_stride) {
        index = cursor.index; // continue from the previous call
        position = cursor.position;
    } else {
        index = entry * m_stride;
        position = g.positions[NarrowCast<std::size_t>(entry)];
    }
    if (!cursor.walker) {
        cursor.walker.emplace(m_data, position);
    }
    RecordWalker& walker = *cursor.walker;
    walker.Seek(position);
    const char* problem = nullptr;
    const std::uint64_t end = first + count;
    while (index < end) {
        const auto record = Identify(walker, &problem);
        if (!record) {
            break; // cannot happen within Count(); the scan validated the data
        }
        if (record->group == group) {
            if (index >= first) {
                visit(walker.Peek(NarrowCast<std::size_t>(record->size)).first(NarrowCast<std::size_t>(record->size)));
            }
            ++index;
        }
        walker.Advance(record->size);
    }
    cursor.index = index;
    cursor.position = walker.Position();
}

} // namespace mdf::detail
