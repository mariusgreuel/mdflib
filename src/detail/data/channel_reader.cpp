//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/data/channel_reader.hpp"

#include <mdf/error.hpp>

#include "detail/file_impl.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>

namespace mdf::detail {

std::size_t RecordsPerChunk(std::size_t record_size) noexcept
{
    constexpr std::size_t chunk_bytes = std::size_t{4} << 20U;
    return record_size == 0 ? 65536U : std::max<std::size_t>(1U, chunk_bytes / record_size);
}

model::Index GoverningArray(const model::ChannelGroup& cg, const model::Channel& ch) noexcept
{
    const model::Channel* c = &ch;
    for (std::size_t depth = 0; depth <= cg.channels.size(); ++depth) {
        if (c->array != model::no_index) {
            return c->array;
        }
        if (c->parent == model::no_index) {
            break;
        }
        c = &cg.channels[c->parent];
    }
    return model::no_index;
}

ElementLayout ResolveElement(const model::File& file, const model::DataGroup& dg, const model::ChannelGroup& cg,
                             const model::Channel& ch, std::uint64_t element)
{
    ElementLayout layout;
    if (element == no_element) {
        return layout;
    }
    const auto index = GoverningArray(cg, ch);
    if (index == model::no_index) {
        throw Error(errc::InvalidArgument, std::format("channel '{}' is not an array", ch.name), ch.fileOffset);
    }
    const auto& array = file.arrays[index];
    if (array.storage == ArrayStorage::ChannelReferences) {
        throw Error(errc::InvalidArgument,
                    std::format("channel '{}': dependency elements are channels of their own", ch.name),
                    ch.fileOffset);
    }
    if (element >= array.ElementCount()) {
        throw Error(errc::OutOfRange,
                    std::format("array element {} out of range (count {})", element, array.ElementCount()));
    }

    // Row-major decomposition: the last dimension varies fastest.
    std::uint64_t k = element;
    std::uint64_t template_index = 0;
    std::uint64_t template_scale = 1;
    for (std::size_t d = array.dimensions.size(); d-- > 0;) {
        const std::uint64_t i = k % array.dimensions[d];
        k /= array.dimensions[d];
        layout.byteDelta += static_cast<std::int64_t>(i) * array.byteFactors[d];
        layout.bitDelta += i * array.bitFactors[d];
        if (d < array.templateDims) {
            template_index += i * template_scale;
            template_scale *= array.dimensions[d];
        }
    }

    if (array.storage == ArrayStorage::CgTemplate) {
        layout.selector.cycleCount = template_index < array.cycleCounts.size() ? array.cycleCounts[template_index] : 0;
        if (template_index != 0) {
            layout.selector.unsortedGroup = dg.channelGroups.size() + array.firstTemplateRecord + template_index - 1U;
        }
    } else if (array.storage == ArrayStorage::DgTemplate) {
        layout.selector.cycleCount = template_index < array.cycleCounts.size() ? array.cycleCounts[template_index] : 0;
        layout.selector.dataLink = template_index < array.dataLinks.size() ? array.dataLinks[template_index] : 0;
    }
    (void)cg;
    return layout;
}

namespace {

model::Channel Shifted(const model::Channel& ch, const ElementLayout& layout)
{
    model::Channel shifted = ch;
    const std::int64_t offset = std::int64_t{ch.byteOffset} + layout.byteDelta;
    if (offset < 0 || offset > std::numeric_limits<std::uint32_t>::max()) {
        throw Error(errc::FormatError, std::format("array element of '{}' lies outside the record", ch.name),
                    ch.fileOffset);
    }
    shifted.byteOffset = static_cast<std::uint32_t>(offset);
    shifted.invalidationBitPos = static_cast<std::uint32_t>(ch.invalidationBitPos + layout.bitDelta);
    return shifted;
}

const model::Channel& SizeChannelOf(const FileImpl& file, const model::Channel& ch)
{
    if (!ch.size.IsValid()) {
        throw Error(errc::FormatError, std::format("channel '{}': size channel not found", ch.name), ch.fileOffset);
    }
    return file.model.dataGroups[ch.size.dg].channelGroups[ch.size.cg].channels[ch.size.ch];
}

} // namespace

SizeReader::SizeReader(const FileImpl& file, const model::ChannelGroup& cg, const model::Channel& ch,
                       const Diagnostics& diagnostics, const std::stop_token& stop)
{
    const auto& size = SizeChannelOf(file, ch);
    const auto& sdg = file.model.dataGroups[ch.size.dg];
    const auto& scg = sdg.channelGroups[ch.size.cg];
    m_decoder.emplace(sdg, scg, size);
    m_converter = Converter(file.model, size.conversion, m_decoder->IsInteger(), diagnostics);
    if (!m_decoder->IsNumeric()) {
        throw Error(errc::FormatError, std::format("size channel '{}' is not numeric", size.name), size.fileOffset);
    }
    if (&scg != &cg) {
        m_group.emplace(file, sdg, scg, diagnostics, stop);
    }
}

SizeReader::Size SizeReader::At(const std::byte* record, std::uint64_t index) const
{
    const std::byte* rec = record;
    if (m_group) {
        if (index >= m_group->SampleCount()) {
            return {0, true, true};
        }
        rec = m_group->Records(index, 1, m_scratch).data();
    }
    Size size;
    size.invalid = m_decoder->IsInvalid(rec);
    const double v = m_converter.ToDouble(m_decoder->Raw(rec, index));
    if (!(v >= 0.0)) {
        size.bad = true;
        return size;
    }
    size.bytes = v >= 9.0e15 ? std::numeric_limits<std::uint64_t>::max() : static_cast<std::uint64_t>(std::llround(v));
    return size;
}

ChannelReader::ChannelReader(const FileImpl& file, const model::DataGroup& dg, const model::ChannelGroup& cg,
                             const model::Channel& ch, const std::stop_token& stop, std::uint64_t element)
    : ChannelReader(file, dg, cg, ch, stop, ResolveElement(file.model, dg, cg, ch, element))
{}

ChannelReader::ChannelReader(const FileImpl& file, const model::DataGroup& dg, const model::ChannelGroup& cg,
                             const model::Channel& ch, const std::stop_token& stop, const ElementLayout& layout)
    : m_channel(Shifted(ch, layout)), m_diagnostics(file.logger),
      m_group(file, dg, cg, m_diagnostics, stop, layout.selector), m_decoder(dg, cg, m_channel),
      m_converter(file.model, ch.conversion, m_decoder.IsInteger(), m_diagnostics)
{
    if (m_decoder.IsVlsd()) {
        m_signalData.emplace(file, dg, ch, m_diagnostics, stop);
    }
    if (m_decoder.IsVlsc() || m_decoder.IsMaximumLength()) {
        m_size.emplace(file, cg, ch, m_diagnostics, stop);
    }
}

void ChannelReader::WarnOnce(bool& flag, std::string_view message) const
{
    if (!flag) {
        flag = true;
        m_diagnostics.Warning({"CN", m_channel.fileOffset}, "channel '{}': {}", m_channel.name, message);
    }
}

std::span<const std::byte> ChannelReader::Bytes(const std::byte* record, std::uint64_t index, ViewBuffer& scratch) const
{
    if (m_decoder.IsVlsc()) {
        const auto size = m_size->At(record, index);
        if (size.bad) {
            WarnOnce(m_warnedSize, "size channel value is negative or missing; empty values used");
            return {};
        }
        const auto value = m_signalData->SizedValue(m_decoder.SignalDataOffset(record), index, size.bytes, scratch);
        if (!value) {
            WarnOnce(m_warnedRange, "value lies outside the variable length data; empty values used");
            return {};
        }
        return *value;
    }
    if (m_signalData) {
        return m_signalData->Value(m_decoder.SignalDataOffset(record), index, scratch);
    }
    const auto field = m_decoder.FieldBytes(record);
    if (m_decoder.IsMaximumLength()) {
        const auto size = m_size->At(record, index);
        if (size.bad) {
            WarnOnce(m_warnedSize, "size channel value is negative or missing; empty values used");
            return {};
        }
        if (size.bytes > field.size()) {
            WarnOnce(m_warnedRange, "size channel value exceeds the reserved bytes; clipped");
            return field;
        }
        return field.first(static_cast<std::size_t>(size.bytes));
    }
    return field;
}

std::string ChannelReader::Text(const std::byte* record, std::uint64_t index, ViewBuffer& scratch) const
{
    return DecodeText(Bytes(record, index, scratch), m_decoder.Encoding());
}

bool ChannelReader::IsInvalid(const std::byte* record, std::uint64_t index) const
{
    if (m_decoder.IsInvalid(record)) {
        return true;
    }
    return m_size && m_size->At(record, index).invalid;
}

} // namespace mdf::detail
