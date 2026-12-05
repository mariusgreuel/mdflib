//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// Compositions (structures, arrays) and size channels of mdf::Channel
// (decision D24).

#include <mdf/channel.hpp>
#include <mdf/data_group.hpp>
#include <mdf/error.hpp>

#include "detail/access.hpp"
#include "detail/conv/converter.hpp"
#include "detail/data/channel_reader.hpp"
#include "detail/file_impl.hpp"
#include "detail/model/model.hpp"

#include <format>

namespace mdf {

using detail::Access;
using detail::model::no_index;

namespace {

/// Channel handle for a resolved reference.
std::optional<Channel> HandleOf(const detail::FileImpl* file, const detail::model::ChannelRef& ref) noexcept
{
    if (!ref.IsValid()) {
        return std::nullopt;
    }
    const auto& dg = file->model.dataGroups[ref.dg];
    const auto& cg = dg.channelGroups[ref.cg];
    return Access::Make<mdf::Channel>(file, &dg, &cg, &cg.channels[ref.ch]);
}

} // namespace

ChannelGroup Channel::Group() const noexcept
{
    return Access::Make<mdf::ChannelGroup>(m_file, m_dg, m_cg);
}

std::optional<Channel> Channel::Parent() const noexcept
{
    if (m_ch->parent == no_index) {
        return std::nullopt;
    }
    const auto* parent = &m_cg->channels[m_ch->parent];
    // Keep the element if the parent belongs to the same array.
    const bool same_array = detail::GoverningArray(*m_cg, *parent) == detail::GoverningArray(*m_cg, *m_ch);
    return Access::Make<mdf::Channel>(m_file, m_dg, m_cg, parent, same_array ? m_element : no_element);
}

std::vector<Channel> Channel::Members() const
{
    std::vector<mdf::Channel> result;
    result.reserve(m_ch->members.size());
    for (const auto index : m_ch->members) {
        result.push_back(Access::Make<mdf::Channel>(m_file, m_dg, m_cg, &m_cg->channels[index], m_element));
    }
    return result;
}

std::optional<ArrayInfo> Channel::Array() const
{
    if (m_ch->array == no_index) {
        return std::nullopt;
    }
    const auto& array = m_file->model.arrays[m_ch->array];
    ArrayInfo info;
    info.type = array.type;
    info.storage = array.storage;
    info.flags = array.flags;
    info.dimensions = array.dimensions;
    const detail::Diagnostics diagnostics(m_file->logger);
    for (std::size_t d = 0; d < array.axisValues.size(); ++d) {
        const auto conversion = d < array.axisConversions.size() ? array.axisConversions[d] : no_index;
        const detail::Converter converter(m_file->model, conversion, false, diagnostics);
        std::vector<double> values;
        values.reserve(array.axisValues[d].size());
        for (const double raw : array.axisValues[d]) {
            values.push_back(converter.ToDouble(raw));
        }
        info.fixedAxes.push_back(std::move(values));
    }
    return info;
}

std::uint64_t Channel::ElementCount() const noexcept
{
    const auto index = detail::GoverningArray(*m_cg, *m_ch);
    return index == no_index ? 0 : m_file->model.arrays[index].ElementCount();
}

Channel Channel::Element(std::uint64_t index) const
{
    if (m_element != no_element) {
        throw Error(errc::InvalidArgument, std::format("channel '{}' is already an array element", m_ch->name));
    }
    const auto array_index = detail::GoverningArray(*m_cg, *m_ch);
    if (array_index == no_index) {
        throw Error(errc::InvalidArgument, std::format("channel '{}' is not an array", m_ch->name));
    }
    const auto& array = m_file->model.arrays[array_index];
    if (index >= array.ElementCount()) {
        throw Error(errc::OutOfRange,
                    std::format("array element {} out of range (count {})", index, array.ElementCount()));
    }
    if (array.storage == ArrayStorage::ChannelReferences) {
        if (index >= array.elements.size() || !array.elements[index].IsValid()) {
            throw Error(errc::InvalidLink,
                        std::format("channel '{}': dependency {} does not refer to a channel", m_ch->name, index));
        }
        return *HandleOf(m_file, array.elements[index]);
    }
    return Access::Make<mdf::Channel>(m_file, m_dg, m_cg, m_ch, index);
}

Channel Channel::Element(std::span<const std::uint64_t> indices) const
{
    const auto array_index = detail::GoverningArray(*m_cg, *m_ch);
    if (array_index == no_index) {
        throw Error(errc::InvalidArgument, std::format("channel '{}' is not an array", m_ch->name));
    }
    const auto& dims = m_file->model.arrays[array_index].dimensions;
    if (indices.size() != dims.size()) {
        throw Error(errc::InvalidArgument,
                    std::format("{} indices given for an array of {} dimensions", indices.size(), dims.size()));
    }
    std::uint64_t flat = 0;
    for (std::size_t d = 0; d < dims.size(); ++d) {
        if (indices[d] >= dims[d]) {
            throw Error(errc::OutOfRange,
                        std::format("index {} of dimension {} out of range (size {})", indices[d], d, dims[d]));
        }
        flat = flat * dims[d] + indices[d];
    }
    return Element(flat);
}

std::optional<std::uint64_t> Channel::ElementIndex() const noexcept
{
    if (m_element == no_element) {
        return std::nullopt;
    }
    return m_element;
}

std::vector<std::optional<Channel>> Channel::AxisChannels() const
{
    std::vector<std::optional<mdf::Channel>> result;
    if (m_ch->array == no_index) {
        return result;
    }
    for (const auto& ref : m_file->model.arrays[m_ch->array].axes) {
        result.push_back(HandleOf(m_file, ref));
    }
    return result;
}

std::optional<Channel> Channel::SizeChannel() const noexcept
{
    return HandleOf(m_file, m_ch->size);
}

} // namespace mdf
