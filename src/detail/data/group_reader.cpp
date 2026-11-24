#include "detail/data/group_reader.hpp"

#include <mdf/error.hpp>

#include "detail/diagnostics.hpp"
#include "detail/mdf4/block.hpp"
#include "detail/util/cancellation.hpp"
#include "detail/util/endian.hpp"
#include "detail/util/narrow.hpp"

#include <format>

namespace mdf::detail {

GroupReader::GroupReader(const FileSource& source, const model::DataGroup& dg, const model::ChannelGroup& cg,
                         const Diagnostics& diagnostics, const std::stop_token& stop)
{
    if (dg.channelGroups.size() != 1U) {
        throw Error(errc::UnsupportedFeature, "reading unsorted data groups is not supported yet", dg.fileOffset);
    }
    if (cg.IsVlsd() || cg.IsVlsc()) {
        throw Error(errc::InvalidArgument, "variable length channel groups have no records to read", cg.fileOffset);
    }

    m_recordSize = std::size_t{dg.recordIdSize} + cg.dataBytes + cg.invalidationBytes;
    m_data = DataStream::Open(source, dg.dataLink, "DT", diagnostics, stop);
    m_sampleCount = cg.cycleCount;

    if (m_recordSize != 0) {
        const std::uint64_t available = m_data.Size() / m_recordSize;
        if (available < m_sampleCount) {
            diagnostics.Warning({"CG", cg.fileOffset}, "data holds {} of {} records; reading the available records",
                                available, m_sampleCount);
            m_sampleCount = available;
        }
        if (m_data.Size() % m_recordSize != 0 && available >= cg.cycleCount) {
            diagnostics.Debug({"DG", dg.fileOffset}, "{} trailing bytes after the last record",
                              m_data.Size() - cg.cycleCount * m_recordSize);
        }
    }
}

void GroupReader::CheckCancelled(const std::stop_token& stop)
{
    ThrowIfCancelled(stop);
}

std::span<const std::byte> GroupReader::Records(std::uint64_t first, std::size_t count,
                                                std::vector<std::byte>& scratch) const
{
    if (m_recordSize == 0) {
        return {};
    }
    return m_data.View(first * m_recordSize, count * m_recordSize, scratch);
}

SignalData::SignalData(const FileSource& source, const model::Channel& ch, const Diagnostics& diagnostics,
                       const std::stop_token& stop)
{
    if (ch.dataLink != 0) {
        const auto block = mdf4::Block::ReadHeader(source, ch.dataLink);
        if (block.Type() == "CG") {
            throw Error(errc::UnsupportedFeature,
                        std::format("channel '{}': VLSD channel groups (unsorted data) are not supported yet", ch.name),
                        ch.fileOffset);
        }
    }
    m_data = DataStream::Open(source, ch.dataLink, "SD", diagnostics, stop);
}

std::span<const std::byte> SignalData::Value(std::uint64_t offset, std::vector<std::byte>& scratch) const
{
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
