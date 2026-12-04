//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <mdf/data_group.hpp>
#include <mdf/error.hpp>

#include "detail/access.hpp"
#include "detail/file_impl.hpp"
#include "detail/data/channel_reader.hpp"
#include "detail/model/model.hpp"
#include "detail/util/cancellation.hpp"

#include <cmath>
#include <format>

namespace mdf {

using detail::Access;

// --- DataGroup ----------------------------------------------------------------

std::string_view DataGroup::Comment() const noexcept
{
    return m_dg->comment.text;
}
std::string_view DataGroup::CommentXml() const noexcept
{
    return m_dg->comment.xml;
}
std::uint8_t DataGroup::RecordIdSize() const noexcept
{
    return m_dg->recordIdSize;
}

bool DataGroup::IsSorted() const noexcept
{
    // Several channel groups (including VLSD groups) share one data block only
    // when records are distinguished by record IDs, i.e. unsorted.
    return m_dg->channelGroups.size() <= 1;
}

std::size_t DataGroup::ChannelGroupCount() const noexcept
{
    return m_dg->channelGroups.size();
}

ChannelGroup DataGroup::ChannelGroup(std::size_t index) const
{
    if (index >= m_dg->channelGroups.size()) {
        throw Error(errc::OutOfRange,
                    std::format("channel group index {} out of range (count {})", index, m_dg->channelGroups.size()));
    }
    return Access::Make<mdf::ChannelGroup>(m_file, m_dg, &m_dg->channelGroups[index]);
}

std::vector<ChannelGroup> DataGroup::ChannelGroups() const
{
    std::vector<mdf::ChannelGroup> result;
    result.reserve(m_dg->channelGroups.size());
    for (const auto& cg : m_dg->channelGroups) {
        result.push_back(Access::Make<mdf::ChannelGroup>(m_file, m_dg, &cg));
    }
    return result;
}

// --- ChannelGroup -------------------------------------------------------------

std::string_view ChannelGroup::Name() const noexcept
{
    return m_cg->acquisitionName;
}
std::string_view ChannelGroup::Comment() const noexcept
{
    return m_cg->comment.text;
}
std::string_view ChannelGroup::CommentXml() const noexcept
{
    return m_cg->comment.xml;
}
std::uint64_t ChannelGroup::RecordId() const noexcept
{
    return m_cg->recordId;
}
std::uint64_t ChannelGroup::SampleCount() const noexcept
{
    return m_cg->cycleCount;
}
std::uint16_t ChannelGroup::Flags() const noexcept
{
    return m_cg->flags;
}
bool ChannelGroup::IsVariableLength() const noexcept
{
    return m_cg->IsVlsd() || m_cg->IsVlsc();
}
std::uint32_t ChannelGroup::DataBytes() const noexcept
{
    return m_cg->dataBytes;
}
std::uint32_t ChannelGroup::InvalidationBytes() const noexcept
{
    return m_cg->invalidationBytes;
}
std::size_t ChannelGroup::ChannelCount() const noexcept
{
    return m_cg->channels.size();
}

Channel ChannelGroup::Channel(std::size_t index) const
{
    if (index >= m_cg->channels.size()) {
        throw Error(errc::OutOfRange,
                    std::format("channel index {} out of range (count {})", index, m_cg->channels.size()));
    }
    return Access::Make<mdf::Channel>(m_file, m_dg, m_cg, &m_cg->channels[index]);
}

std::vector<Channel> ChannelGroup::Channels() const
{
    std::vector<mdf::Channel> result;
    result.reserve(m_cg->channels.size());
    for (const auto& ch : m_cg->channels) {
        result.push_back(Access::Make<mdf::Channel>(m_file, m_dg, m_cg, &ch));
    }
    return result;
}

std::optional<Channel> ChannelGroup::Master() const noexcept
{
    if (m_cg->master == detail::model::no_index) {
        return std::nullopt;
    }
    return Access::Make<mdf::Channel>(m_file, m_dg, m_cg, &m_cg->channels[m_cg->master]);
}

std::optional<Channel> ChannelGroup::FindChannel(std::string_view name) const noexcept
{
    for (const auto& ch : m_cg->channels) {
        if (ch.name == name) {
            return Access::Make<mdf::Channel>(m_file, m_dg, m_cg, &ch);
        }
    }
    return std::nullopt;
}

std::optional<SourceInfo> ChannelGroup::Source() const noexcept
{
    if (m_cg->source == detail::model::no_index) {
        return std::nullopt;
    }
    return Access::Make<mdf::SourceInfo>(&m_file->model.sources[m_cg->source]);
}

} // namespace mdf

// --- FindSampleRange ------------------------------------------------------------

namespace mdf {

SampleRange ChannelGroup::FindSampleRange(double begin, double end, std::stop_token stop) const
{
    if (std::isnan(begin) || std::isnan(end)) {
        throw Error(errc::InvalidArgument, "time range bounds must not be NaN");
    }
    if (m_cg->master == detail::model::no_index) {
        throw Error(errc::InvalidArgument, "channel group has no master channel", m_cg->fileOffset);
    }
    const auto& master = m_cg->channels[m_cg->master];
    const detail::ChannelReader reader(*m_file, *m_dg, *m_cg, master, stop);
    const auto& decoder = reader.Decoder();
    if (!decoder.IsNumeric()) {
        throw Error(errc::InvalidArgument, std::format("master channel '{}' is not numeric", master.name),
                    master.fileOffset);
    }
    const auto& group = reader.Group();
    const std::uint64_t n = group.SampleCount();
    if (n == 0) {
        return {0, 0};
    }

    detail::ViewBuffer scratch;
    const auto value = [&](std::uint64_t i) {
        detail::ThrowIfCancelled(stop);
        const auto record = group.Records(i, 1, scratch);
        return reader.Conversion().ToDouble(decoder.Raw(record.data(), i));
    };

    // Binary search for a non-decreasing master. Every probe must lie between
    // the values already seen on either side; otherwise it is not monotonic.
    const double first_value = value(0);
    const double last_value = value(n - 1);
    bool monotonic = !std::isnan(first_value) && !std::isnan(last_value) && first_value <= last_value;
    const auto lower_bound = [&](double x) {
        std::uint64_t lo = 0;
        std::uint64_t hi = n;
        double below = first_value;
        double above = last_value;
        while (monotonic && lo < hi) {
            const std::uint64_t mid = lo + (hi - lo) / 2U;
            const double v = value(mid);
            if (std::isnan(v) || v < below || v > above) {
                monotonic = false;
                break;
            }
            if (v < x) {
                lo = mid + 1U;
                below = v;
            } else {
                hi = mid;
                above = v;
            }
        }
        return lo;
    };
    if (monotonic) {
        const std::uint64_t first = lower_bound(begin);
        const std::uint64_t last = begin < end ? lower_bound(end) : first;
        if (monotonic) {
            return {first, last - first};
        }
    }

    const detail::Diagnostics diagnostics(m_file->logger);
    diagnostics.Warning({"CN", master.fileOffset}, "master channel '{}' is not monotonic; scanning all {} samples",
                        master.name, n);
    std::uint64_t first = n;
    std::uint64_t last = 0;
    const std::size_t record_size = group.RecordSize();
    group.ForEachChunk(0, n, detail::RecordsPerChunk(record_size), stop,
                       [&](std::uint64_t chunk_first, std::span<const std::byte> records, std::size_t count) {
                           for (std::size_t i = 0; i < count; ++i) {
                               const std::uint64_t index = chunk_first + i;
                               const double v =
                                   reader.Conversion().ToDouble(decoder.Raw(records.data() + i * record_size, index));
                               if (v >= begin && v < end) {
                                   first = std::min(first, index);
                                   last = index + 1U;
                               }
                           }
                       });
    return first < last ? SampleRange{first, last - first} : SampleRange{n, 0};
}

} // namespace mdf
