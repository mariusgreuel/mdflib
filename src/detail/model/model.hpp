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
    std::int64_t start_time_ns = 0; ///< ns since 1970-01-01 (UTC unless local_time)
    std::optional<std::int16_t> tz_offset_min;
    std::optional<std::int16_t> dst_offset_min;
    bool local_time = false;
    std::uint8_t time_class = 0;
    std::optional<double> start_angle_rad;
    std::optional<double> start_distance_m;
    Comment comment;
    std::vector<std::pair<std::string, std::string>> properties; ///< <common_properties> <e name=...>
};

struct HistoryEntry
{
    std::int64_t time_ns = 0;
    std::optional<std::int16_t> tz_offset_min;
    std::optional<std::int16_t> dst_offset_min;
    bool local_time = false;
    Comment comment;
    std::string tool_id;
    std::string tool_vendor;
    std::string tool_version;
    std::string user_name;
};

struct SourceInfo
{
    std::string name;
    std::string path;
    Comment comment;
    SourceType type = SourceType::other;
    BusType bus_type = BusType::none;
    bool simulated = false;
    std::uint64_t file_offset = 0;
};

/// cc_ref entry: none (NIL), a text, or a nested conversion.
using ConversionRef = std::variant<std::monostate, std::string, Index>;

struct Conversion
{
    ConversionType type = ConversionType::identity;
    std::string name;
    Comment unit;
    Comment comment;
    std::optional<std::uint8_t> precision;
    std::optional<std::pair<double, double>> physical_range;
    std::uint16_t flags = 0;
    std::vector<double> values;          ///< cc_val (REAL); empty for bitfield_text
    std::vector<std::uint64_t> masks;    ///< cc_val (UINT64) for bitfield_text
    std::vector<ConversionRef> refs;     ///< cc_ref
    Index inverse = no_index;
    std::uint64_t file_offset = 0;
};

struct Channel
{
    std::string name;
    Comment unit;
    bool has_unit = false; ///< cn_md_unit present (an empty unit is still a unit)
    Comment comment;
    ChannelType type = ChannelType::fixed_length;
    SyncType sync_type = SyncType::none;
    DataType data_type = DataType::unsigned_le;
    std::uint32_t byte_offset = 0;
    std::uint8_t bit_offset = 0;
    std::uint32_t bit_count = 0;
    std::uint32_t flags = 0;
    std::uint32_t invalidation_bit_pos = 0;
    std::optional<std::uint8_t> precision;
    std::optional<std::pair<double, double>> value_range;
    std::optional<std::pair<double, double>> limit;
    std::optional<std::pair<double, double>> limit_extended;
    Index conversion = no_index;
    Index source = no_index;
    std::uint64_t data_link = 0;        ///< cn_data (signal data / referenced block), interpreted later
    std::uint64_t composition_link = 0; ///< cn_composition (not yet supported)
    std::uint64_t file_offset = 0;
};

struct ChannelGroup
{
    std::string acquisition_name;
    Comment comment;
    Index source = no_index;
    std::uint64_t record_id = 0;
    std::uint64_t cycle_count = 0;
    std::uint16_t flags = 0;
    std::uint16_t path_separator = 0;
    std::uint32_t data_bytes = 0;
    std::uint32_t invalidation_bytes = 0;
    std::vector<Channel> channels;
    Index master = no_index; ///< index into channels
    std::uint64_t file_offset = 0;

    [[nodiscard]] bool is_vlsd() const noexcept { return (flags & 0x01U) != 0; }
    [[nodiscard]] bool is_vlsc() const noexcept { return (flags & 0x20U) != 0; }
    /// For VLSD/VLSC groups, data_bytes and invalidation_bytes form one 64-bit total length.
    [[nodiscard]] std::uint64_t vl_data_length() const noexcept
    {
        return (static_cast<std::uint64_t>(invalidation_bytes) << 32U) | data_bytes;
    }
};

struct DataGroup
{
    Comment comment;
    std::uint8_t record_id_size = 0;
    std::uint64_t data_link = 0;
    std::vector<ChannelGroup> channel_groups;
    std::uint64_t file_offset = 0;
};

struct File
{
    Version version;
    std::string version_string;
    std::string program_id;
    bool finalized = true;
    std::uint16_t unfinalized_flags = 0;
    std::uint16_t custom_unfinalized_flags = 0;
    Header header;
    std::vector<HistoryEntry> history;
    std::vector<DataGroup> data_groups;
    std::vector<Conversion> conversions;
    std::vector<SourceInfo> sources;
};

} // namespace mdf::detail::model
