//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <mdf/error.hpp>
#include <mdf/sample_reader.hpp>

#include "detail/access.hpp"
#include "detail/data/channel_reader.hpp"
#include "detail/file_impl.hpp"
#include "detail/util/cancellation.hpp"

#include <format>
#include <utility>

namespace mdf {

namespace detail {

struct SampleReaderImpl
{
    struct Entry
    {
        ChannelDecoder decoder;
        Converter converter;
        std::vector<double> raw;
        std::vector<double> physical;
        std::vector<std::uint8_t> invalid;
    };

    SampleReaderImpl(const Access::ChannelParts& group, std::span<const mdf::Channel> channels, SampleRange range,
                     std::size_t chunk_size)
        : diagnostics(group.file->logger), reader(*group.file, *group.dg, *group.cg, diagnostics, std::stop_token{}),
          next(range.first), end(range.first + reader.ClipCount(range.first, range.count)),
          chunk(std::max<std::size_t>(chunk_size, 1U))
    {
        entries.reserve(channels.size());
        for (const auto& channel : channels) {
            const auto parts = Access::Parts(channel);
            if (parts.cg != group.cg) {
                throw Error(errc::InvalidArgument,
                            std::format("channel '{}' does not belong to the channel group", parts.ch->name));
            }
            ChannelDecoder decoder(*parts.dg, *parts.cg, *parts.ch);
            if (!decoder.IsNumeric()) {
                throw Error(
                    errc::InvalidArgument,
                    std::format("channel '{}' is not numeric; use Channel::ReadText or ReadBytes", parts.ch->name));
            }
            Converter converter(parts.file->model, parts.ch->conversion, decoder.IsInteger(), diagnostics);
            entries.push_back({std::move(decoder), std::move(converter), {}, {}, {}});
        }
    }

    void Seek(SampleRange range)
    {
        next = range.first;
        end = range.first + reader.ClipCount(range.first, range.count);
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
        const auto records = reader.Records(next, n, scratch);
        const std::byte* base = records.data();
        const std::size_t record_size = reader.RecordSize();
        for (auto& e : entries) {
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
    GroupReader reader;
    std::vector<Entry> entries;
    ViewBuffer scratch;
    std::uint64_t next;
    std::uint64_t end;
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
