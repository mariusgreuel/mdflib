#include "detail/access.hpp"
#include "detail/model/model.hpp"

#include <mdf/data_group.hpp>
#include <mdf/error.hpp>

#include <format>

namespace mdf {

using detail::Access;

// --- DataGroup ----------------------------------------------------------------

std::string_view DataGroup::comment() const noexcept { return dg_->comment.text; }
std::string_view DataGroup::comment_xml() const noexcept { return dg_->comment.xml; }
std::uint8_t DataGroup::record_id_size() const noexcept { return dg_->record_id_size; }

bool DataGroup::is_sorted() const noexcept
{
    // Several channel groups (including VLSD groups) share one data block only
    // when records are distinguished by record IDs, i.e. unsorted.
    return dg_->channel_groups.size() <= 1;
}

std::size_t DataGroup::channel_group_count() const noexcept { return dg_->channel_groups.size(); }

ChannelGroup DataGroup::channel_group(std::size_t index) const
{
    if (index >= dg_->channel_groups.size()) {
        throw Error(errc::out_of_range, std::format("channel group index {} out of range (count {})", index,
                                                    dg_->channel_groups.size()));
    }
    return Access::make<ChannelGroup>(file_, &dg_->channel_groups[index]);
}

std::vector<ChannelGroup> DataGroup::channel_groups() const
{
    std::vector<ChannelGroup> result;
    result.reserve(dg_->channel_groups.size());
    for (const auto& cg : dg_->channel_groups) {
        result.push_back(Access::make<ChannelGroup>(file_, &cg));
    }
    return result;
}

// --- ChannelGroup -------------------------------------------------------------

std::string_view ChannelGroup::name() const noexcept { return cg_->acquisition_name; }
std::string_view ChannelGroup::comment() const noexcept { return cg_->comment.text; }
std::string_view ChannelGroup::comment_xml() const noexcept { return cg_->comment.xml; }
std::uint64_t ChannelGroup::record_id() const noexcept { return cg_->record_id; }
std::uint64_t ChannelGroup::sample_count() const noexcept { return cg_->cycle_count; }
std::uint16_t ChannelGroup::flags() const noexcept { return cg_->flags; }
bool ChannelGroup::is_variable_length() const noexcept { return cg_->is_vlsd() || cg_->is_vlsc(); }
std::uint32_t ChannelGroup::data_bytes() const noexcept { return cg_->data_bytes; }
std::uint32_t ChannelGroup::invalidation_bytes() const noexcept { return cg_->invalidation_bytes; }
std::size_t ChannelGroup::channel_count() const noexcept { return cg_->channels.size(); }

Channel ChannelGroup::channel(std::size_t index) const
{
    if (index >= cg_->channels.size()) {
        throw Error(errc::out_of_range,
                    std::format("channel index {} out of range (count {})", index, cg_->channels.size()));
    }
    return Access::make<Channel>(file_, &cg_->channels[index]);
}

std::vector<Channel> ChannelGroup::channels() const
{
    std::vector<Channel> result;
    result.reserve(cg_->channels.size());
    for (const auto& ch : cg_->channels) {
        result.push_back(Access::make<Channel>(file_, &ch));
    }
    return result;
}

std::optional<Channel> ChannelGroup::master() const noexcept
{
    if (cg_->master == detail::model::no_index) {
        return std::nullopt;
    }
    return Access::make<Channel>(file_, &cg_->channels[cg_->master]);
}

std::optional<Channel> ChannelGroup::find_channel(std::string_view name) const noexcept
{
    for (const auto& ch : cg_->channels) {
        if (ch.name == name) {
            return Access::make<Channel>(file_, &ch);
        }
    }
    return std::nullopt;
}

std::optional<SourceInfo> ChannelGroup::source() const noexcept
{
    if (cg_->source == detail::model::no_index) {
        return std::nullopt;
    }
    return Access::make<SourceInfo>(&file_->sources[cg_->source]);
}

} // namespace mdf
