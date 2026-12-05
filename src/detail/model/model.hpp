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

/// Location of a channel: indices into File::dataGroups, DataGroup::channelGroups
/// and ChannelGroup::channels.
struct ChannelRef
{
    Index dg = no_index;
    Index cg = no_index;
    Index ch = no_index;

    [[nodiscard]] bool IsValid() const noexcept { return ch != no_index; }
    friend bool operator==(const ChannelRef&, const ChannelRef&) = default;
};

/// A channel array (MDF 4 CABLOCK chain, MDF 3 CDBLOCK), attached to the
/// channel that is its first element ("template").
///
/// Dimensions are flattened: a chain of CN-template CABLOCKs (array of
/// arrays) adds its dimensions after those of the first CABLOCK (spec 6.21.2).
/// Element k is the row-major flat index over all dimensions. The first
/// `templateDims` dimensions select a CG/DG-template element; all others
/// shift the byte offset and invalidation bit position of the template.
struct ChannelArray
{
    ArrayType type = ArrayType::Array;
    ArrayStorage storage = ArrayStorage::CnTemplate;
    std::uint32_t flags = 0;              ///< ca_flags of the first CABLOCK
    std::vector<std::uint64_t> dimensions; ///< N(d) for all dimensions
    std::size_t templateDims = 0;
    std::vector<std::int64_t> byteFactors;  ///< f(d) per dimension (0 for template dimensions)
    std::vector<std::uint64_t> bitFactors;  ///< invalidation bit factors per dimension
    std::vector<std::vector<double>> axisValues; ///< fixed axes (raw), per dimension of the first CABLOCK
    std::vector<Index> axisConversions;          ///< per dimension of the first CABLOCK (or empty)
    std::vector<ChannelRef> axes;                ///< axis channels, per dimension (or empty)
    std::vector<ChannelRef> inputQuantities;     ///< per dimension (or empty)
    ChannelRef outputQuantity;
    ChannelRef comparisonQuantity;
    std::vector<std::uint64_t> cycleCounts; ///< CG/DG template: per template element
    std::vector<std::uint64_t> dataLinks;   ///< DG template: per template element
    /// CG template: index of element 1 in DataGroup::templateRecords.
    std::size_t firstTemplateRecord = 0;
    std::vector<ChannelRef> elements; ///< MDF 3 CDBLOCK: the element channels

    // Links resolved after parsing (CN block offsets; 0 = none).
    std::vector<std::uint64_t> axisLinks;
    std::vector<std::uint64_t> inputLinks;
    std::uint64_t outputLink = 0;
    std::uint64_t comparisonLink = 0;
    std::vector<std::uint64_t> elementLinks;

    /// Number of elements (product of the dimensions).
    [[nodiscard]] std::uint64_t ElementCount() const noexcept
    {
        std::uint64_t n = 1;
        for (const auto d : dimensions) {
            n *= d;
        }
        return dimensions.empty() ? 0 : n;
    }
    /// Number of elements selected by the template dimensions.
    [[nodiscard]] std::uint64_t TemplateCount() const noexcept
    {
        std::uint64_t n = 1;
        for (std::size_t d = 0; d < templateDims && d < dimensions.size(); ++d) {
            n *= dimensions[d];
        }
        return n;
    }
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
    std::uint64_t compositionLink = 0; ///< cn_composition
    std::uint64_t sizeLink = 0;        ///< size channel (MLSD: cn_data, VLSC: cn_cn_size)
    ChannelRef size;                   ///< resolved size channel
    /// Virtual channels: raw value = sample index * samplingRate if > 0 (MDF 3
    /// virtual time channel), otherwise the sample index (MDF 4).
    double samplingRate = 0.0;
    /// Compositions: channels of a group form a flat list in depth-first order;
    /// structure members and array-of-structure members follow their parent.
    Index parent = no_index;
    std::vector<Index> members;
    Index array = no_index; ///< index into File::arrays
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
    /// Remote master (cg_cg_master): the main channel group of the logical group.
    std::uint64_t remoteMasterLink = 0;
    Index mainDg = no_index;
    Index mainCg = no_index;
    /// Samples readable in the logical group (smallest cycle count of its members).
    std::uint64_t sampleLimit = UINT64_MAX;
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
    /// CG-template array elements 1..N-1: extra record IDs with the layout of
    /// channel group `cg`. In the unsorted index they follow the channel groups.
    struct TemplateRecord
    {
        std::uint64_t recordId = 0;
        Index cg = no_index;
    };
    std::vector<TemplateRecord> templateRecords;
    std::uint64_t fileOffset = 0;

    /// Several kinds of records share the data block (record IDs required).
    [[nodiscard]] bool IsUnsorted() const noexcept { return channelGroups.size() > 1 || !templateRecords.empty(); }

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
    std::vector<ChannelArray> arrays;
};

} // namespace mdf::detail::model
