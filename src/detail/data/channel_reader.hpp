//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Everything needed to read the values of one channel: record access,
// decoding, conversion, signal data (VLSD/VLSC), size channels (MLSD/VLSC)
// and the layout of array elements.

#include "detail/conv/converter.hpp"
#include "detail/data/channel_decoder.hpp"
#include "detail/data/group_reader.hpp"
#include "detail/diagnostics.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace mdf::detail {

struct FileImpl;

/// Element index of a channel handle that is not an array element.
inline constexpr std::uint64_t no_element = std::numeric_limits<std::uint64_t>::max();

/// Number of records per chunk so that a chunk stays around 4 MiB.
[[nodiscard]] std::size_t RecordsPerChunk(std::size_t record_size) noexcept;

/// The array that element indices of `ch` refer to: the channel's own array,
/// or the nearest ancestor's (structure members of an array of structures).
[[nodiscard]] model::Index GoverningArray(const model::ChannelGroup& cg, const model::Channel& ch) noexcept;

/// How element `element` of the governing array is read: shifts of the byte
/// offset and invalidation bit, and the records (CG/DG template).
struct ElementLayout
{
    std::int64_t byteDelta = 0;
    std::uint64_t bitDelta = 0;
    RecordSelector selector;
};

/// Throws errc::OutOfRange for an element beyond the array.
[[nodiscard]] ElementLayout ResolveElement(const model::File& file, const model::DataGroup& dg,
                                           const model::ChannelGroup& cg, const model::Channel& ch,
                                           std::uint64_t element);

/// Values of the size channel of an MLSD or VLSC channel.
class SizeReader
{
public:
    SizeReader(const FileImpl& file, const model::ChannelGroup& cg, const model::Channel& ch,
               const Diagnostics& diagnostics, const std::stop_token& stop);

    struct Size
    {
        std::uint64_t bytes = 0;
        bool invalid = false; ///< the size channel's value is invalid
        bool bad = false;     ///< negative, NaN or missing
    };

    /// Size for sample `index`, whose record (of the reading channel's group) is `record`.
    [[nodiscard]] Size At(const std::byte* record, std::uint64_t index) const;

private:
    std::optional<ChannelDecoder> m_decoder;
    Converter m_converter;
    std::optional<GroupReader> m_group; ///< set if the size channel is in another channel group
    mutable ViewBuffer m_scratch;
};

class ChannelReader
{
public:
    ChannelReader(const FileImpl& file, const model::DataGroup& dg, const model::ChannelGroup& cg,
                  const model::Channel& ch, const std::stop_token& stop, std::uint64_t element = no_element);

    /// The channel as read (for array elements: with the element's offsets).
    [[nodiscard]] const model::Channel& Model() const noexcept { return m_channel; }
    [[nodiscard]] const GroupReader& Group() const noexcept { return m_group; }
    [[nodiscard]] const ChannelDecoder& Decoder() const noexcept { return m_decoder; }
    [[nodiscard]] const Converter& Conversion() const noexcept { return m_converter; }

    /// Value bytes of record `index`: field bytes (MLSD: the used part), or
    /// the VLSD/VLSC value.
    [[nodiscard]] std::span<const std::byte> Bytes(const std::byte* record, std::uint64_t index, ViewBuffer& scratch) const;
    /// Decoded string value (Text channels).
    [[nodiscard]] std::string Text(const std::byte* record, std::uint64_t index, ViewBuffer& scratch) const;
    /// Invalidation bit, or an invalid size channel value (MLSD/VLSC).
    [[nodiscard]] bool IsInvalid(const std::byte* record, std::uint64_t index) const;

private:
    ChannelReader(const FileImpl& file, const model::DataGroup& dg, const model::ChannelGroup& cg,
                  const model::Channel& ch, const std::stop_token& stop, const ElementLayout& layout);

    void WarnOnce(bool& flag, std::string_view message) const;

    model::Channel m_channel;
    Diagnostics m_diagnostics;
    GroupReader m_group;
    ChannelDecoder m_decoder;
    Converter m_converter;
    std::optional<SignalData> m_signalData;
    std::optional<SizeReader> m_size;
    mutable bool m_warnedSize = false;
    mutable bool m_warnedRange = false;
};

} // namespace mdf::detail
