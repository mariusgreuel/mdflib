#include <mdf/data_group.hpp>
#include <mdf/error.hpp>

#include "detail/access.hpp"
#include "detail/file_impl.hpp"
#include "detail/model/model.hpp"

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
