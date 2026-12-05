//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <mdf/channel.hpp>
#include <mdf/conversion.hpp>

#include "detail/access.hpp"
#include "detail/conv/converter.hpp"
#include "detail/data/channel_reader.hpp"
#include "detail/diagnostics.hpp"
#include "detail/file_impl.hpp"
#include "detail/model/model.hpp"

namespace mdf {

using detail::Access;
using detail::model::no_index;

// --- SourceInfo ---------------------------------------------------------------

std::string_view SourceInfo::Name() const noexcept
{
    return m_si->name;
}
std::string_view SourceInfo::Path() const noexcept
{
    return m_si->path;
}
std::string_view SourceInfo::Comment() const noexcept
{
    return m_si->comment.text;
}
SourceType SourceInfo::Type() const noexcept
{
    return m_si->type;
}
BusType SourceInfo::BusType() const noexcept
{
    return m_si->busType;
}
bool SourceInfo::IsSimulated() const noexcept
{
    return m_si->simulated;
}

// --- Channel ------------------------------------------------------------------

std::string_view Channel::Name() const noexcept
{
    return m_ch->name;
}

std::string_view Channel::Unit() const noexcept
{
    if (m_ch->hasUnit) {
        return m_ch->unit.text;
    }
    if (m_ch->conversion != no_index) {
        return m_file->model.conversions[m_ch->conversion].unit.text;
    }
    return {};
}

std::string_view Channel::Comment() const noexcept
{
    return m_ch->comment.text;
}
std::string_view Channel::CommentXml() const noexcept
{
    return m_ch->comment.xml;
}
ChannelType Channel::Type() const noexcept
{
    return m_ch->type;
}
SyncType Channel::SyncType() const noexcept
{
    return m_ch->syncType;
}
DataType Channel::DataType() const noexcept
{
    return m_ch->dataType;
}
std::size_t Channel::Index() const noexcept
{
    return static_cast<std::size_t>(m_ch - m_cg->channels.data());
}

bool Channel::IsMaster() const noexcept
{
    return m_ch->type == ChannelType::Master || m_ch->type == ChannelType::VirtualMaster;
}

namespace {

/// Offsets of an element handle (no shift for other handles or on error).
detail::ElementLayout LayoutOf(const detail::Access::ChannelParts& p) noexcept
{
    try {
        return detail::ResolveElement(p.file->model, *p.dg, *p.cg, *p.ch, p.element);
    } catch (...) {
        return {};
    }
}

} // namespace

std::uint32_t Channel::ByteOffset() const noexcept
{
    return static_cast<std::uint32_t>(std::int64_t{m_ch->byteOffset} + LayoutOf(Access::Parts(*this)).byteDelta);
}
std::uint8_t Channel::BitOffset() const noexcept
{
    return m_ch->bitOffset;
}
std::uint32_t Channel::BitCount() const noexcept
{
    return m_ch->bitCount;
}
std::uint32_t Channel::Flags() const noexcept
{
    return m_ch->flags;
}
bool Channel::AllValuesInvalid() const noexcept
{
    return (m_ch->flags & 0x01U) != 0;
}
bool Channel::HasInvalidationBit() const noexcept
{
    return (m_ch->flags & 0x02U) != 0;
}
std::uint32_t Channel::InvalidationBitPosition() const noexcept
{
    return static_cast<std::uint32_t>(m_ch->invalidationBitPos + LayoutOf(Access::Parts(*this)).bitDelta);
}
std::optional<std::uint8_t> Channel::Precision() const noexcept
{
    return m_ch->precision;
}
std::optional<std::pair<double, double>> Channel::ValueRange() const noexcept
{
    return m_ch->valueRange;
}
std::optional<std::pair<double, double>> Channel::Limits() const noexcept
{
    return m_ch->limit;
}
std::optional<std::pair<double, double>> Channel::ExtendedLimits() const noexcept
{
    return m_ch->limitExtended;
}

std::optional<Conversion> Channel::Conversion() const noexcept
{
    if (m_ch->conversion == no_index) {
        return std::nullopt;
    }
    return Access::Make<mdf::Conversion>(&m_file->model, &m_file->model.conversions[m_ch->conversion]);
}

std::optional<SourceInfo> Channel::Source() const noexcept
{
    if (m_ch->source == no_index) {
        return std::nullopt;
    }
    return Access::Make<mdf::SourceInfo>(&m_file->model.sources[m_ch->source]);
}

// --- Conversion ---------------------------------------------------------------

ConversionType Conversion::Type() const noexcept
{
    return m_cc->type;
}
std::string_view Conversion::Name() const noexcept
{
    return m_cc->name;
}
std::string_view Conversion::Unit() const noexcept
{
    return m_cc->unit.text;
}
std::string_view Conversion::Comment() const noexcept
{
    return m_cc->comment.text;
}
std::string_view Conversion::CommentXml() const noexcept
{
    return m_cc->comment.xml;
}
std::optional<std::uint8_t> Conversion::Precision() const noexcept
{
    return m_cc->precision;
}
std::optional<std::pair<double, double>> Conversion::PhysicalRange() const noexcept
{
    return m_cc->physicalRange;
}
std::span<const double> Conversion::Values() const noexcept
{
    return m_cc->values;
}
std::span<const std::uint64_t> Conversion::BitMasks() const noexcept
{
    return m_cc->masks;
}
std::size_t Conversion::ReferenceCount() const noexcept
{
    return m_cc->refs.size();
}

std::optional<std::string_view> Conversion::ReferenceText(std::size_t index) const noexcept
{
    if (index >= m_cc->refs.size()) {
        return std::nullopt;
    }
    if (const auto* text = std::get_if<std::string>(&m_cc->refs[index])) {
        return std::string_view(*text);
    }
    return std::nullopt;
}

std::optional<Conversion> Conversion::ReferenceConversion(std::size_t index) const noexcept
{
    if (index >= m_cc->refs.size()) {
        return std::nullopt;
    }
    if (const auto* cc = std::get_if<detail::model::Index>(&m_cc->refs[index])) {
        return Access::Make<mdf::Conversion>(m_file, &m_file->conversions[*cc]);
    }
    return std::nullopt;
}

std::string_view Conversion::Formula() const noexcept
{
    if (m_cc->type != ConversionType::Algebraic) {
        return {};
    }
    return ReferenceText(0).value_or(std::string_view{});
}

std::optional<Conversion> Conversion::Inverse() const noexcept
{
    if (m_cc->inverse == no_index) {
        return std::nullopt;
    }
    return Access::Make<mdf::Conversion>(m_file, &m_file->conversions[m_cc->inverse]);
}

} // namespace mdf

namespace mdf {

bool Channel::IsNumeric() const noexcept
{
    switch (m_ch->type) {
    case ChannelType::VirtualMaster:
    case ChannelType::VirtualData:
        return true;
    case ChannelType::FixedLength:
    case ChannelType::Master:
    case ChannelType::Synchronization:
        return m_ch->dataType <= mdf::DataType::FloatBe;
    default:
        return false;
    }
}

ConvertedValue Conversion::Convert(double raw) const
{
    const auto index = static_cast<detail::model::Index>(m_cc - m_file->conversions.data());
    return detail::Converter(*m_file, index, false, detail::Diagnostics{}).Convert(raw);
}

ConvertedValue Conversion::Convert(std::string_view raw) const
{
    const auto index = static_cast<detail::model::Index>(m_cc - m_file->conversions.data());
    return detail::Converter(*m_file, index, false, detail::Diagnostics{}).Convert(raw);
}

} // namespace mdf
