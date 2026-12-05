//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <mdf/error.hpp>
#include <mdf/sample_reader.hpp>

#include "detail/access.hpp"
#include "detail/data/channel_reader.hpp"
#include "detail/file_impl.hpp"
#include "detail/model/resolve.hpp"
#include "detail/util/cancellation.hpp"

#include <algorithm>
#include <format>
#include <memory>
#include <utility>

namespace mdf {

namespace detail {

struct SampleReaderImpl
{
    /// Records of one channel group (or array element) read for the entries.
    struct Source
    {
        const model::ChannelGroup* cg;
        RecordSelector selector;
        GroupReader reader;
        ViewBuffer scratch;
        std::span<const std::byte> records;
    };

    struct Entry
    {
        std::size_t source;
        ChannelDecoder decoder;
        Converter converter;
        std::vector<double> raw;
        std::vector<double> physical;
        std::vector<std::uint8_t> invalid;
    };

    static bool SameSelector(const RecordSelector& a, const RecordSelector& b) noexcept
    {
        return a.dataLink == b.dataLink && a.unsortedGroup == b.unsortedGroup && a.cycleCount == b.cycleCount;
    }

    static std::pair<model::Index, model::Index> KeyOf(const model::File& file, const model::DataGroup* dg,
                                                       const model::ChannelGroup* cg) noexcept
    {
        const auto d = static_cast<model::Index>(dg - file.dataGroups.data());
        const auto g = static_cast<model::Index>(cg - dg->channelGroups.data());
        return model::LogicalGroupOf(file, d, g);
    }

    SampleReaderImpl(const Access::ChannelParts& group, std::span<const mdf::Channel> channels, SampleRange range,
                     std::size_t chunk_size)
        : diagnostics(group.file->logger), chunk(std::max<std::size_t>(chunk_size, 1U))
    {
        const auto& file = *group.file;
        const auto logical = KeyOf(file.model, group.dg, group.cg);
        const auto source_for = [&](const model::DataGroup* dg, const model::ChannelGroup* cg,
                                    const RecordSelector& selector) {
            for (std::size_t i = 0; i < sources.size(); ++i) {
                if (sources[i]->cg == cg && SameSelector(sources[i]->selector, selector)) {
                    return i;
                }
            }
            sources.push_back(std::make_unique<Source>(
                Source{cg, selector, GroupReader(file, *dg, *cg, diagnostics, std::stop_token{}, selector), {}, {}}));
            return sources.size() - 1U;
        };
        (void)source_for(group.dg, group.cg, {});

        entries.reserve(channels.size());
        for (const auto& channel : channels) {
            const auto parts = Access::Parts(channel);
            if (parts.file != group.file || (parts.cg != group.cg && KeyOf(file.model, parts.dg, parts.cg) != logical)) {
                throw Error(errc::InvalidArgument,
                            std::format("channel '{}' does not belong to the channel group", parts.ch->name));
            }
            const auto layout = ResolveElement(file.model, *parts.dg, *parts.cg, *parts.ch, parts.element);
            model::Channel shifted = *parts.ch;
            shifted.byteOffset = static_cast<std::uint32_t>(std::int64_t{shifted.byteOffset} + layout.byteDelta);
            shifted.invalidationBitPos = static_cast<std::uint32_t>(shifted.invalidationBitPos + layout.bitDelta);
            ChannelDecoder decoder(*parts.dg, *parts.cg, shifted);
            if (!decoder.IsNumeric()) {
                throw Error(
                    errc::InvalidArgument,
                    std::format("channel '{}' is not numeric; use Channel::ReadText or ReadBytes", parts.ch->name));
            }
            Converter converter(file.model, parts.ch->conversion, decoder.IsInteger(), diagnostics);
            const std::size_t source = source_for(parts.dg, parts.cg, layout.selector);
            entries.push_back({source, std::move(decoder), std::move(converter), {}, {}, {}});
        }
        Seek(range);
    }

    void Seek(SampleRange range)
    {
        next = range.first;
        std::uint64_t count = range.count;
        for (const auto& s : sources) {
            count = s->reader.ClipCount(range.first, count);
        }
        end = range.first + count;
    }

    bool Next(const std::stop_token& stop)
    {
        ThrowIfCancelled(stop);
        if (next >= end) {
            chunkCount = 0;
            for (auto& e : entries) {
                e.raw.clear();
                e.physical.clear();
                e.invalid.clear();
            }
            return false;
        }
        const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(chunk, end - next));
        for (auto& s : sources) {
            s->records = s->reader.Records(next, n, s->scratch);
        }
        for (auto& e : entries) {
            const auto& s = *sources[e.source];
            const std::byte* base = s.records.data();
            const std::size_t record_size = s.reader.RecordSize();
            e.raw.resize(n);
            e.physical.resize(n);
            e.invalid.resize(n);
            e.decoder.RawBulk(base, n, record_size, next, e.raw.data());
            e.converter.ToDoubleBulk(e.raw.data(), e.physical.data(), n);
            if (e.decoder.HasInvalidation()) {
                for (std::size_t i = 0; i < n; ++i) {
                    e.invalid[i] = e.decoder.IsInvalid(base + i * record_size) ? 1U : 0U;
                }
            } else {
                std::fill(e.invalid.begin(), e.invalid.end(), std::uint8_t{0});
            }
        }
        chunkFirst = next;
        chunkCount = n;
        next += n;
        return true;
    }

    const Entry& At(std::size_t index) const
    {
        if (index >= entries.size()) {
            throw Error(errc::OutOfRange,
                        std::format("channel index {} out of range (count {})", index, entries.size()));
        }
        return entries[index];
    }

    Diagnostics diagnostics;
    std::vector<std::unique_ptr<Source>> sources;
    std::vector<Entry> entries;
    std::uint64_t next = 0;
    std::uint64_t end = 0;
    std::size_t chunk;
    std::uint64_t chunkFirst = 0;
    std::size_t chunkCount = 0;
};

} // namespace detail

SampleReader::SampleReader(const ChannelGroup& group, std::span<const Channel> channels, SampleRange range,
                           std::size_t chunk_size)
    : m_impl(new detail::SampleReaderImpl(detail::Access::Parts(group), channels, range, chunk_size))
{}

SampleReader::SampleReader(const ChannelGroup& group, std::initializer_list<Channel> channels, SampleRange range,
                           std::size_t chunk_size)
    : SampleReader(group, std::span<const Channel>(channels.begin(), channels.size()), range, chunk_size)
{}

SampleReader::SampleReader(SampleReader&& other) noexcept : m_impl(std::exchange(other.m_impl, nullptr)) {}

SampleReader& SampleReader::operator=(SampleReader&& other) noexcept
{
    if (this != &other) {
        delete m_impl;
        m_impl = std::exchange(other.m_impl, nullptr);
    }
    return *this;
}

SampleReader::~SampleReader()
{
    delete m_impl;
}

void SampleReader::Seek(SampleRange range)
{
    m_impl->Seek(range);
}

bool SampleReader::Next(std::stop_token stop)
{
    return m_impl->Next(stop);
}

std::uint64_t SampleReader::ChunkFirstSample() const noexcept
{
    return m_impl->chunkFirst;
}

std::size_t SampleReader::ChunkSampleCount() const noexcept
{
    return m_impl->chunkCount;
}

std::size_t SampleReader::ChannelCount() const noexcept
{
    return m_impl->entries.size();
}

std::span<const double> SampleReader::Raw(std::size_t index) const
{
    return m_impl->At(index).raw;
}

std::span<const double> SampleReader::Physical(std::size_t index) const
{
    return m_impl->At(index).physical;
}

std::span<const std::uint8_t> SampleReader::Invalid(std::size_t index) const
{
    return m_impl->At(index).invalid;
}

} // namespace mdf
