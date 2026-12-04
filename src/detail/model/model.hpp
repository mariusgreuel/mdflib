//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Version-neutral in-memory description of an MDF file (metadata only).
// Produced by the MDF3/MDF4 parsers, consumed by the public API wrappers.
// Immutable after parsing, hence safe for concurrent readers.

#include <mdf/types.hpp>

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace mdf::detail::model {

using Index = std::uint32_t;
inline constexpr Index no_index = std::numeric_limits<Index>::max();

/// A TX or MD block. For MD (XML) blocks, `text` holds the content of the
/// root's <TX> element and `xml` the raw XML; for TX blocks `xml` is empty.
struct Comment
{
    std::string text;
    std::string xml;
};

struct Header
{
    std::int64_t startTimeNs = 0; ///< ns since 1970-01-01 (UTC unless localTime)
    std::optional<std::int16_t> tzOffsetMin;
    std::optional<std::int16_t> dstOffsetMin;
    bool localTime = false;
    std::uint8_t timeClass = 0;
    std::optional<double> startAngleRad;
    std::optional<double> startDistanceM;
    Comment comment;
    std::vector<std::pair<std::string, std::string>> properties; ///< <common_properties> <e name=...>
};

struct HistoryEntry
{
    std::int64_t timeNs = 0;
    std::optional<std::int16_t> tzOffsetMin;
    std::optional<std::int16_t> dstOffsetMin;
    bool localTime = false;
    Comment comment;
    std::string toolId;
    std::string toolVendor;
    std::string toolVersion;
    std::string userName;
};

struct SourceInfo
{
    std::string name;
    std::string path;
    Comment comment;
    SourceType type = SourceType::Other;
    BusType busType = BusType::None;
    bool simulated = false;
    std::uint64_t fileOffset = 0;
};

/// cc_ref entry: none (NIL), a text, or a nested conversion.
using ConversionRef = std::variant<std::monostate, std::string, Index>;

struct Conversion
{
    ConversionType type = ConversionType::Identity;
    std::string name;
    Comment unit;
    Comment comment;
    std::optional<std::uint8_t> precision;
    std::optional<std::pair<double, double>> physicalRange;
    std::uint16_t flags = 0;
    std::vector<double> values;       ///< cc_val (REAL); empty for bitfield_text
    std::vector<std::uint64_t> masks; ///< cc_val (UINT64) for bitfield_text
    std::vector<ConversionRef> refs;  ///< cc_ref
    Index inverse = no_index;
    /// Table without interpolation picks the next lower key (MDF 3) instead of
    /// the nearest one (MDF 4).
    bool stepTable = false;
    std::uint64_t fileOffset = 0;
};

struct Channel
{
    std::string name;
    Comment unit;
    bool hasUnit = false; ///< cn_md_unit present (an empty unit is still a unit)
    Comment comment;
    ChannelType type = ChannelType::FixedLength;
    SyncType syncType = SyncType::None;
    DataType dataType = DataType::UnsignedLe;
    std::uint32_t byteOffset = 0;
    std::uint8_t bitOffset = 0;
    std::uint32_t bitCount = 0;
    std::uint32_t flags = 0;
    std::uint32_t invalidationBitPos = 0;
    std::optional<std::uint8_t> precision;
    std::optional<std::pair<double, double>> valueRange;
    std::optional<std::pair<double, double>> limit;
    std::optional<std::pair<double, double>> limitExtended;
    Index conversion = no_index;
    Index source = no_index;
    std::uint64_t dataLink = 0;        ///< cn_data (signal data / referenced block), interpreted later
    std::uint64_t compositionLink = 0; ///< cn_composition (not yet supported)
    /// Virtual channels: raw value = sample index * samplingRate if > 0 (MDF 3
    /// virtual time channel), otherwise the sample index (MDF 4).
    double samplingRate = 0.0;
    std::uint64_t fileOffset = 0;
};

struct ChannelGroup
{
    std::string acquisitionName;
    Comment comment;
    Index source = no_index;
    std::uint64_t recordId = 0;
    std::uint64_t cycleCount = 0;
    std::uint16_t flags = 0;
    std::uint16_t pathSeparator = 0;
    std::uint32_t dataBytes = 0;
    std::uint32_t invalidationBytes = 0;
    std::vector<Channel> channels;
    Index master = no_index; ///< index into channels
    std::uint64_t fileOffset = 0;

    [[nodiscard]] bool IsVlsd() const noexcept { return (flags & 0x01U) != 0; }
    [[nodiscard]] bool IsVlsc() const noexcept { return (flags & 0x20U) != 0; }
    /// For VLSD/VLSC groups, dataBytes and invalidationBytes form one 64-bit total length.
    [[nodiscard]] std::uint64_t VlDataLength() const noexcept
    {
        return (static_cast<std::uint64_t>(invalidationBytes) << 32U) | dataBytes;
    }
};

struct DataGroup
{
    Comment comment;
    std::uint8_t recordIdSize = 0; ///< bytes of the record ID before each record
    /// MDF 3 with two record IDs: the record ID is repeated after each record.
    bool trailingRecordId = false;
    /// MDF 3: dataLink points to the records themselves (no block header); the
    /// data length follows from the channel groups' record sizes and counts.
    bool rawData = false;
    std::uint64_t dataLink = 0;
    std::vector<ChannelGroup> channelGroups;
    std::uint64_t fileOffset = 0;

    /// Bytes per record of `cg` in the data block, record IDs included.
    [[nodiscard]] std::uint64_t RecordSize(const ChannelGroup& cg) const noexcept
    {
        return std::uint64_t{recordIdSize} * (trailingRecordId ? 2U : 1U) + cg.dataBytes + cg.invalidationBytes;
    }
};

struct File
{
    Version version;
    std::string versionString;
    std::string programId;
    bool finalized = true;
    std::uint16_t unfinalizedFlags = 0;
    std::uint16_t customUnfinalizedFlags = 0;
    Header header;
    std::vector<HistoryEntry> history;
    std::vector<DataGroup> dataGroups;
    std::vector<Conversion> conversions;
    std::vector<SourceInfo> sources;
};

} // namespace mdf::detail::model
