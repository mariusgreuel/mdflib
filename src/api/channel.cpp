#include "detail/access.hpp"
#include "detail/model/model.hpp"

#include <mdf/channel.hpp>
#include <mdf/conversion.hpp>

namespace mdf {

using detail::Access;
using detail::model::no_index;

// --- SourceInfo ---------------------------------------------------------------

std::string_view SourceInfo::name() const noexcept { return si_->name; }
std::string_view SourceInfo::path() const noexcept { return si_->path; }
std::string_view SourceInfo::comment() const noexcept { return si_->comment.text; }
SourceType SourceInfo::type() const noexcept { return si_->type; }
BusType SourceInfo::bus_type() const noexcept { return si_->bus_type; }
bool SourceInfo::is_simulated() const noexcept { return si_->simulated; }

// --- Channel ------------------------------------------------------------------

std::string_view Channel::name() const noexcept { return ch_->name; }

std::string_view Channel::unit() const noexcept
{
    if (ch_->has_unit) {
        return ch_->unit.text;
    }
    if (ch_->conversion != no_index) {
        return file_->conversions[ch_->conversion].unit.text;
    }
    return {};
}

std::string_view Channel::comment() const noexcept { return ch_->comment.text; }
std::string_view Channel::comment_xml() const noexcept { return ch_->comment.xml; }
ChannelType Channel::type() const noexcept { return ch_->type; }
SyncType Channel::sync_type() const noexcept { return ch_->sync_type; }
DataType Channel::data_type() const noexcept { return ch_->data_type; }

bool Channel::is_master() const noexcept
{
    return ch_->type == ChannelType::master || ch_->type == ChannelType::virtual_master;
}

std::uint32_t Channel::byte_offset() const noexcept { return ch_->byte_offset; }
std::uint8_t Channel::bit_offset() const noexcept { return ch_->bit_offset; }
std::uint32_t Channel::bit_count() const noexcept { return ch_->bit_count; }
std::uint32_t Channel::flags() const noexcept { return ch_->flags; }
bool Channel::all_values_invalid() const noexcept { return (ch_->flags & 0x01U) != 0; }
bool Channel::has_invalidation_bit() const noexcept { return (ch_->flags & 0x02U) != 0; }
std::uint32_t Channel::invalidation_bit_position() const noexcept { return ch_->invalidation_bit_pos; }
std::optional<std::uint8_t> Channel::precision() const noexcept { return ch_->precision; }
std::optional<std::pair<double, double>> Channel::value_range() const noexcept { return ch_->value_range; }
std::optional<std::pair<double, double>> Channel::limits() const noexcept { return ch_->limit; }
std::optional<std::pair<double, double>> Channel::extended_limits() const noexcept { return ch_->limit_extended; }

std::optional<Conversion> Channel::conversion() const noexcept
{
    if (ch_->conversion == no_index) {
        return std::nullopt;
    }
    return Access::make<Conversion>(file_, &file_->conversions[ch_->conversion]);
}

std::optional<SourceInfo> Channel::source() const noexcept
{
    if (ch_->source == no_index) {
        return std::nullopt;
    }
    return Access::make<SourceInfo>(&file_->sources[ch_->source]);
}

// --- Conversion ---------------------------------------------------------------

ConversionType Conversion::type() const noexcept { return cc_->type; }
std::string_view Conversion::name() const noexcept { return cc_->name; }
std::string_view Conversion::unit() const noexcept { return cc_->unit.text; }
std::string_view Conversion::comment() const noexcept { return cc_->comment.text; }
std::string_view Conversion::comment_xml() const noexcept { return cc_->comment.xml; }
std::optional<std::uint8_t> Conversion::precision() const noexcept { return cc_->precision; }
std::optional<std::pair<double, double>> Conversion::physical_range() const noexcept { return cc_->physical_range; }
std::span<const double> Conversion::values() const noexcept { return cc_->values; }
std::span<const std::uint64_t> Conversion::bit_masks() const noexcept { return cc_->masks; }
std::size_t Conversion::reference_count() const noexcept { return cc_->refs.size(); }

std::optional<std::string_view> Conversion::reference_text(std::size_t index) const noexcept
{
    if (index >= cc_->refs.size()) {
        return std::nullopt;
    }
    if (const auto* text = std::get_if<std::string>(&cc_->refs[index])) {
        return std::string_view(*text);
    }
    return std::nullopt;
}

std::optional<Conversion> Conversion::reference_conversion(std::size_t index) const noexcept
{
    if (index >= cc_->refs.size()) {
        return std::nullopt;
    }
    if (const auto* cc = std::get_if<detail::model::Index>(&cc_->refs[index])) {
        return Access::make<Conversion>(file_, &file_->conversions[*cc]);
    }
    return std::nullopt;
}

std::string_view Conversion::formula() const noexcept
{
    if (cc_->type != ConversionType::algebraic) {
        return {};
    }
    return reference_text(0).value_or(std::string_view{});
}

std::optional<Conversion> Conversion::inverse() const noexcept
{
    if (cc_->inverse == no_index) {
        return std::nullopt;
    }
    return Access::make<Conversion>(file_, &file_->conversions[cc_->inverse]);
}

} // namespace mdf
