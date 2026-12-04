//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/data/group_reader.hpp"

#include <mdf/error.hpp>

#include "detail/diagnostics.hpp"
#include "detail/file_impl.hpp"
#include "detail/io/file_source.hpp"
#include "detail/mdf4/block.hpp"
#include "detail/util/cancellation.hpp"
#include "detail/util/endian.hpp"
#include "detail/util/narrow.hpp"

#include <cstring>
#include <format>

namespace mdf::detail {

namespace {

std::size_t GroupIndex(const model::DataGroup& dg, const model::ChannelGroup& cg)
{
    for (std::size_t i = 0; i < dg.channelGroups.size(); ++i) {
        if (&dg.channelGroups[i] == &cg) {
            return i;
        }
    }
    throw Error(errc::InvalidArgument, "channel group does not belong to the data group", cg.fileOffset);
}

std::shared_ptr<const UnsortedIndex> UnsortedIndexOf(const FileImpl& file, const model::DataGroup& dg,
                                                     const std::stop_token& stop)
{
    if (dg.recordIdSize == 0) {
        throw Error(errc::FormatError, "unsorted data group without record IDs", dg.fileOffset);
    }
    return file.IndexFor(dg, stop);
}

} // namespace

DataStream OpenRawData(const FileSource& source, const model::DataGroup& dg, const Diagnostics& diagnostics)
{
    if (dg.dataLink == 0) {
        return {};
    }
    if (dg.dataLink > source.Size()) {
        throw Error(errc::InvalidLink, "data block link points outside the file", dg.fileOffset);
    }
    std::uint64_t size = 0;
    for (const auto& cg : dg.channelGroups) {
        const std::uint64_t record_size = dg.RecordSize(cg);
        const std::uint64_t bytes = record_size != 0 && cg.cycleCount > UINT64_MAX / record_size
                                        ? UINT64_MAX
                                        : record_size * cg.cycleCount;
        size = bytes > UINT64_MAX - size ? UINT64_MAX : size + bytes;
    }
    const std::uint64_t available = source.Size() - dg.dataLink;
    if (size > available) {
        diagnostics.Warning({"DG", dg.fileOffset}, "data block exceeds the end of the file by {} bytes",
                            size - available);
        size = available;
    }
    return DataStream::OpenRaw(source, dg.dataLink, size);
}

GroupReader::GroupReader(const FileImpl& file, const model::DataGroup& dg, const model::ChannelGroup& cg,
                         const Diagnostics& diagnostics, const std::stop_token& stop)
{
    if (cg.IsVlsd() || cg.IsVlsc()) {
        throw Error(errc::InvalidArgument, "variable length channel groups have no records to read", cg.fileOffset);
    }
    m_recordSize = NarrowCast<std::size_t>(dg.RecordSize(cg));
    m_sampleCount = cg.cycleCount;

    std::uint64_t available = 0;
    if (dg.channelGroups.size() > 1U) {
        m_index = UnsortedIndexOf(file, dg, stop);
        m_group = GroupIndex(dg, cg);
        available = m_index->Count(m_group);
    } else {
        m_data = dg.rawData ? OpenRawData(*file.source, dg, diagnostics)
                            : DataStream::Open(*file.source, dg.dataLink, "DT", file.cache.get(), diagnostics, stop);
        if (m_recordSize == 0) {
            return;
        }
        available = m_data.Size() / m_recordSize;
        if (m_data.Size() % m_recordSize != 0 && available >= cg.cycleCount) {
            diagnostics.Debug({"DG", dg.fileOffset}, "{} trailing bytes after the last record",
                              m_data.Size() - cg.cycleCount * m_recordSize);
        }
    }
    if (available < m_sampleCount) {
        diagnostics.Warning({"CG", cg.fileOffset}, "data holds {} of {} records; reading the available records",
                            available, m_sampleCount);
        m_sampleCount = available;
    }
}

void GroupReader::CheckCancelled(const std::stop_token& stop)
{
    ThrowIfCancelled(stop);
}

std::span<const std::byte> GroupReader::Records(std::uint64_t first, std::size_t count, ViewBuffer& scratch) const
{
    if (m_recordSize == 0 || count == 0) {
        return {};
    }
    if (!m_index) {
        return m_data.View(first * m_recordSize, count * m_recordSize, scratch);
    }
    scratch.pin.reset();
    scratch.bytes.resize(count * m_recordSize);
    std::byte* out = scratch.bytes.data();
    m_index->ForEach(m_group, first, count, m_cursor, [&](std::span<const std::byte> record) {
        std::memcpy(out, record.data(), m_recordSize);
        out += m_recordSize;
    });
    return scratch.bytes;
}

SignalData::SignalData(const FileImpl& file, const model::DataGroup& dg, const model::Channel& ch,
                       const Diagnostics& diagnostics, const std::stop_token& stop)
{
    if (ch.dataLink != 0) {
        const auto block = mdf4::Block::ReadHeader(*file.source, ch.dataLink);
        if (block.Type() == "CG") {
            // VLSD channel group: the n-th VL record holds the value of sample n.
            for (std::size_t i = 0; i < dg.channelGroups.size(); ++i) {
                const auto& cg = dg.channelGroups[i];
                if (cg.fileOffset == ch.dataLink && cg.IsVlsd()) {
                    m_index = UnsortedIndexOf(file, dg, stop);
                    m_group = i;
                    return;
                }
            }
            throw Error(errc::InvalidLink,
                        std::format("channel '{}': signal data link to a channel group that is not a VLSD channel "
                                    "group of the same data group",
                                    ch.name),
                        ch.fileOffset);
        }
    }
    m_data = DataStream::Open(*file.source, ch.dataLink, "SD", file.cache.get(), diagnostics, stop);
}

std::span<const std::byte> SignalData::Value(std::uint64_t offset, std::uint64_t sample, ViewBuffer& scratch) const
{
    if (m_index) {
        if (sample >= m_index->Count(m_group)) {
            throw Error(errc::FormatError,
                        std::format("no VLSD record for sample {} ({} records)", sample, m_index->Count(m_group)));
        }
        const std::size_t header = m_index->RecordIdSize() + 4U;
        m_index->ForEach(m_group, sample, 1, m_cursor, [&](std::span<const std::byte> record) {
            scratch.pin.reset();
            scratch.bytes.assign(record.begin() + static_cast<std::ptrdiff_t>(header), record.end());
        });
        return scratch.bytes;
    }
    if (offset > m_data.Size() || m_data.Size() - offset < 4U) {
        throw Error(errc::FormatError,
                    std::format("signal data offset {} outside the signal data ({} bytes)", offset, m_data.Size()));
    }
    std::byte length_bytes[4];
    m_data.Read(offset, length_bytes);
    const std::uint32_t length = LoadLe<std::uint32_t>(length_bytes);
    if (m_data.Size() - offset - 4U < length) {
        throw Error(errc::FormatError,
                    std::format("signal data value of {} bytes at offset {} exceeds the signal data", length, offset));
    }
    return m_data.View(offset + 4U, length, scratch);
}

} // namespace mdf::detail
