//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/data/unsorted_index.hpp"

#include "detail/diagnostics.hpp"
#include "detail/util/cancellation.hpp"
#include "detail/util/endian.hpp"
#include "detail/util/narrow.hpp"

#include <algorithm>

namespace mdf::detail {

namespace {

constexpr std::size_t npos = static_cast<std::size_t>(-1);
constexpr std::uint64_t cancel_check_interval = 65536;

std::uint64_t LoadRecordId(const std::byte* p, std::uint8_t size) noexcept
{
    switch (size) {
    case 1:
        return static_cast<std::uint8_t>(*p);
    case 2:
        return LoadLe<std::uint16_t>(p);
    case 4:
        return LoadLe<std::uint32_t>(p);
    default:
        return LoadLe<std::uint64_t>(p);
    }
}

} // namespace

std::span<const std::byte> RecordWalker::Peek(std::size_t n)
{
    const std::uint64_t window_end = m_windowStart + m_window.size();
    if (m_pos < m_windowStart || m_pos + n > window_end) {
        const auto size = NarrowCast<std::size_t>(std::min<std::uint64_t>(std::max(n, window_size), Remaining()));
        m_window = m_data->View(m_pos, size, m_buffer);
        m_windowStart = m_pos;
    }
    return m_window.subspan(NarrowCast<std::size_t>(m_pos - m_windowStart));
}

std::size_t UnsortedIndex::GroupOf(std::uint64_t record_id) const noexcept
{
    if (record_id < m_smallIds.size()) {
        return m_smallIds[NarrowCast<std::size_t>(record_id)];
    }
    const auto it = m_largeIds.find(record_id);
    return it == m_largeIds.end() ? npos : it->second;
}

std::optional<UnsortedIndex::Record> UnsortedIndex::Identify(RecordWalker& walker, const char** problem) const
{
    const std::uint64_t remaining = walker.Remaining();
    if (remaining == 0) {
        return std::nullopt;
    }
    if (remaining < m_idSize) {
        *problem = "truncated record ID";
        return std::nullopt;
    }
    const auto group = GroupOf(LoadRecordId(walker.Peek(m_idSize).data(), m_idSize));
    if (group == npos) {
        *problem = "unknown record ID";
        return std::nullopt;
    }
    std::uint64_t size = m_groups[group].recordSize;
    if (size == 0) { // VL record: record ID, UINT32 length, value
        if (remaining < m_idSize + 4U) {
            *problem = "truncated record";
            return std::nullopt;
        }
        size = m_idSize + 4U + LoadLe<std::uint32_t>(walker.Peek(m_idSize + 4U).data() + m_idSize);
    }
    if (size > remaining) {
        *problem = "truncated record";
        return std::nullopt;
    }
    return Record{group, size};
}

UnsortedIndex UnsortedIndex::Build(DataStream data, const model::DataGroup& dg, const Diagnostics& diagnostics,
                                   const std::stop_token& stop, std::uint64_t stride)
{
    UnsortedIndex index;
    index.m_data = std::move(data);
    index.m_idSize = dg.recordIdSize;
    index.m_stride = std::max<std::uint64_t>(stride, 1U);
    const std::size_t group_count = dg.channelGroups.size() + dg.templateRecords.size();
    index.m_groups.resize(group_count);
    index.m_smallIds.assign(256, npos);

    for (std::size_t i = 0; i < group_count; ++i) {
        const bool is_template = i >= dg.channelGroups.size();
        const auto& cg = is_template ? dg.channelGroups[dg.templateRecords[i - dg.channelGroups.size()].cg]
                                     : dg.channelGroups[i];
        const std::uint64_t record_id =
            is_template ? dg.templateRecords[i - dg.channelGroups.size()].recordId : cg.recordId;
        auto& g = index.m_groups[i];
        g.recordSize = cg.IsVlsd() || cg.IsVlsc() ? 0 : dg.RecordSize(cg);
        if (index.GroupOf(record_id) != npos) {
            diagnostics.Warning({"CG", cg.fileOffset}, "record ID {} is used by several channel groups; ignored",
                                record_id);
            continue;
        }
        if (record_id < index.m_smallIds.size()) {
            index.m_smallIds[NarrowCast<std::size_t>(record_id)] = i;
        } else {
            index.m_largeIds.emplace(record_id, i);
        }
    }

    RecordWalker walker(index.m_data, 0);
    const char* problem = nullptr;
    std::uint64_t records = 0;
    while (true) {
        if (records++ % cancel_check_interval == 0) {
            ThrowIfCancelled(stop);
        }
        const auto record = index.Identify(walker, &problem);
        if (!record) {
            break;
        }
        auto& g = index.m_groups[record->group];
        if (g.count % index.m_stride == 0) {
            g.positions.push_back(walker.Position());
        }
        ++g.count;
        walker.Advance(record->size);
    }
    if (problem != nullptr) {
        diagnostics.Warning({"DG", dg.fileOffset}, "{} at data offset {}; the remaining {} bytes are ignored", problem,
                            walker.Position(), walker.Remaining());
    }
    return index;
}

} // namespace mdf::detail
