//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <mdf/conversion.hpp>
#include <mdf/export.hpp>
#include <mdf/fwd.hpp>
#include <mdf/types.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mdf {

/// Source of a channel or channel group (MDF 4 SIBLOCK / MDF 3 CEBLOCK).
class MDF_API SourceInfo
{
public:
    [[nodiscard]] std::string_view Name() const noexcept;
    [[nodiscard]] std::string_view Path() const noexcept;
    [[nodiscard]] std::string_view Comment() const noexcept;
    [[nodiscard]] SourceType Type() const noexcept;
    [[nodiscard]] mdf::BusType BusType() const noexcept;
    [[nodiscard]] bool IsSimulated() const noexcept;

private:
    friend struct detail::Access;
    explicit SourceInfo(const detail::model::SourceInfo* si) noexcept : m_si(si) {}

    const detail::model::SourceInfo* m_si;
};

/// Description of a channel array (MDF 4 CABLOCK, MDF 3 CDBLOCK); see
/// Channel::Array().
struct ArrayInfo
{
    ArrayType type = ArrayType::Array;
    ArrayStorage storage = ArrayStorage::CnTemplate;
    std::uint32_t flags = 0; ///< raw ca_flags
    /// Number of elements per dimension (nested CN-template arrays included).
    std::vector<std::uint64_t> dimensions;
    /// Fixed axis points (physical values) per dimension; empty if the array
    /// has no fixed axes.
    std::vector<std::vector<double>> fixedAxes;
};

/// A channel (signal) of a channel group.
///
/// Compositions: members of a structure, and the channel describing the
/// members of an array of structures, are channels of the same group that
/// follow their parent (Parent(), Members()). An array channel describes its
/// first element; Element() returns a handle for any element, which reads
/// like an ordinary channel. Element handles of an array of structures also
/// pass the element to their Members().
///
/// Data access: the Read* functions decode the samples in `range` (clipped to
/// the available samples). They resolve the data blocks on each call, so read
/// large ranges at once or use mdf::SampleReader for streaming. They throw
/// mdf::Error: errc::InvalidArgument if the value kind does not fit the
/// channel's data type, errc::UnsupportedFeature for data not supported yet,
/// and mdf::OperationCancelled.
class MDF_API Channel
{
public:
    [[nodiscard]] std::string_view Name() const noexcept;
    /// Physical unit: the channel's own unit, or the conversion's unit if the
    /// channel has none.
    [[nodiscard]] std::string_view Unit() const noexcept;
    [[nodiscard]] std::string_view Comment() const noexcept;
    [[nodiscard]] std::string_view CommentXml() const noexcept;

    [[nodiscard]] ChannelType Type() const noexcept;
    [[nodiscard]] mdf::SyncType SyncType() const noexcept;
    [[nodiscard]] mdf::DataType DataType() const noexcept;
    /// Position in the channel group: ChannelGroup::Channel(Index()) is this channel.
    [[nodiscard]] std::size_t Index() const noexcept;
    [[nodiscard]] bool IsMaster() const noexcept; ///< master or virtual master
    /// True if raw values are numbers (integer, floating-point or virtual).
    [[nodiscard]] bool IsNumeric() const noexcept;

    /// Position in the record (relative to the record data, after the record ID).
    [[nodiscard]] std::uint32_t ByteOffset() const noexcept;
    [[nodiscard]] std::uint8_t BitOffset() const noexcept;
    [[nodiscard]] std::uint32_t BitCount() const noexcept;

    [[nodiscard]] std::uint32_t Flags() const noexcept; ///< raw cn_flags
    [[nodiscard]] bool AllValuesInvalid() const noexcept;
    [[nodiscard]] bool HasInvalidationBit() const noexcept;
    /// Bit position within the invalidation bytes (valid if HasInvalidationBit()).
    [[nodiscard]] std::uint32_t InvalidationBitPosition() const noexcept;

    [[nodiscard]] std::optional<std::uint8_t> Precision() const noexcept;
    [[nodiscard]] std::optional<std::pair<double, double>> ValueRange() const noexcept;
    [[nodiscard]] std::optional<std::pair<double, double>> Limits() const noexcept;
    [[nodiscard]] std::optional<std::pair<double, double>> ExtendedLimits() const noexcept;

    [[nodiscard]] std::optional<mdf::Conversion> Conversion() const noexcept;
    [[nodiscard]] std::optional<SourceInfo> Source() const noexcept;

    /// The channel group holding this channel's records.
    [[nodiscard]] mdf::ChannelGroup Group() const noexcept;

    // --- Compositions and arrays -------------------------------------------------

    /// The structure or array this channel is a member of.
    [[nodiscard]] std::optional<mdf::Channel> Parent() const noexcept;
    /// Members of a structure (or of the structure elements of an array).
    [[nodiscard]] std::vector<mdf::Channel> Members() const;
    /// The array this channel describes (nullopt if it is not an array).
    [[nodiscard]] std::optional<ArrayInfo> Array() const;
    /// Number of elements of the array this channel belongs to (its own, or
    /// that of the array of structures it is a member of); 0 if none.
    [[nodiscard]] std::uint64_t ElementCount() const noexcept;
    /// Element `index` (row-major over all dimensions). For MDF 3 channel
    /// dependencies the element is the referenced channel itself. Throws
    /// errc::OutOfRange, and errc::InvalidArgument if the channel is not an
    /// array or already an element.
    [[nodiscard]] mdf::Channel Element(std::uint64_t index) const;
    /// Element by one index per dimension.
    [[nodiscard]] mdf::Channel Element(std::span<const std::uint64_t> indices) const;
    /// The element index of an element handle.
    [[nodiscard]] std::optional<std::uint64_t> ElementIndex() const noexcept;
    /// Axis channels per dimension (nullopt where an axis has no channel).
    [[nodiscard]] std::vector<std::optional<mdf::Channel>> AxisChannels() const;
    /// The size channel of an MLSD or VLSC channel.
    [[nodiscard]] std::optional<mdf::Channel> SizeChannel() const noexcept;

    /// True if both handles refer to the same channel (and the same array
    /// element) of the same file.
    friend bool operator==(const Channel&, const Channel&) noexcept = default;

    // --- Data access ------------------------------------------------------------

    /// Number of samples available for reading (cg_cycle_count, limited to the
    /// records actually present in the file).
    [[nodiscard]] std::uint64_t AvailableSampleCount(std::stop_token stop = {}) const;

    /// Raw values as double (integers > 2^53 lose precision; use ReadRawInto
    /// with an integer span for exact values). Numeric channels only.
    [[nodiscard]] std::vector<double> ReadRaw(SampleRange range = {}, std::stop_token stop = {}) const;

    /// Physical values: raw values with the conversion applied. Samples whose
    /// conversion result is a text or undefined yield NaN. Also available for
    /// string channels with a text to value conversion.
    [[nodiscard]] std::vector<double> ReadPhysical(SampleRange range = {}, std::stop_token stop = {}) const;

    /// Physical values as text: strings, results of text conversions, or
    /// numbers formatted in shortest round-trip form. Undefined results yield
    /// an empty string. Not available for byte array channels.
    [[nodiscard]] std::vector<std::string> ReadText(SampleRange range = {}, std::stop_token stop = {}) const;

    /// Raw value bytes as stored: the value's bytes in the record, or the
    /// variable length value for VLSD channels. Empty for virtual channels.
    [[nodiscard]] std::vector<std::vector<std::byte>> ReadBytes(SampleRange range = {},
                                                                std::stop_token stop = {}) const;

    /// Invalidation state per sample: 1 = invalid, 0 = valid.
    [[nodiscard]] std::vector<std::uint8_t> ReadInvalid(SampleRange range = {}, std::stop_token stop = {}) const;

    /// Like ReadRaw/ReadPhysical, writing into a caller-provided buffer; reads
    /// at most out.size() samples and returns the number written. The integer
    /// overloads are exact; they require an integer or virtual channel.
    std::size_t ReadRawInto(SampleRange range, std::span<double> out, std::stop_token stop = {}) const;
    std::size_t ReadRawInto(SampleRange range, std::span<std::int64_t> out, std::stop_token stop = {}) const;
    std::size_t ReadRawInto(SampleRange range, std::span<std::uint64_t> out, std::stop_token stop = {}) const;
    std::size_t ReadPhysicalInto(SampleRange range, std::span<double> out, std::stop_token stop = {}) const;

private:
    friend struct detail::Access;
    static constexpr std::uint64_t no_element = std::numeric_limits<std::uint64_t>::max();

    Channel(const detail::FileImpl* file, const detail::model::DataGroup* dg, const detail::model::ChannelGroup* cg,
            const detail::model::Channel* ch, std::uint64_t element = no_element) noexcept
        : m_file(file), m_dg(dg), m_cg(cg), m_ch(ch), m_element(element)
    {}

    const detail::FileImpl* m_file;
    const detail::model::DataGroup* m_dg;
    const detail::model::ChannelGroup* m_cg;
    const detail::model::Channel* m_ch;
    std::uint64_t m_element;
};

} // namespace mdf
