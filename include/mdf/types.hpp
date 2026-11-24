#pragma once

#include <mdf/export.hpp>

#include <cstdint>
#include <string_view>

namespace mdf {

/// How a file is accessed for reading.
enum class IoMode
{
    automatic,     ///< Memory-map on 64-bit platforms, buffered I/O otherwise or on failure
    memory_mapped, ///< Always memory-map; fail if not possible
    buffered,      ///< Buffered I/O via the C++ standard library only
};

/// MDF format version as stored in the file, e.g. 430 for "4.30".
/// (Accessors avoid the names major/minor, which are macros on some platforms.)
struct Version
{
    std::uint16_t number = 0;

    [[nodiscard]] constexpr unsigned major_number() const noexcept { return number / 100U; }
    [[nodiscard]] constexpr unsigned minor_number() const noexcept { return number % 100U; }

    friend constexpr bool operator==(Version, Version) noexcept = default;
    friend constexpr auto operator<=>(Version, Version) noexcept = default;
};

// The enumerations below use the numeric values of the MDF 4 specification.
// Files written by future versions may contain values not listed here; they
// are preserved as-is (the underlying type can hold any value).

enum class ChannelType : std::uint8_t
{
    fixed_length = 0,
    variable_length = 1, ///< VLSD
    master = 2,
    virtual_master = 3,
    synchronization = 4,
    maximum_length = 5, ///< MLSD
    virtual_data = 6,
    variable_length_size = 7, ///< VLSC (MDF 4.3)
};

enum class SyncType : std::uint8_t
{
    none = 0,
    time = 1,
    angle = 2,
    distance = 3,
    index = 4,
};

enum class DataType : std::uint8_t
{
    unsigned_le = 0,
    unsigned_be = 1,
    signed_le = 2,
    signed_be = 3,
    float_le = 4,
    float_be = 5,
    string_latin1 = 6,
    string_utf8 = 7,
    string_utf16_le = 8,
    string_utf16_be = 9,
    byte_array = 10,
    mime_sample = 11,
    mime_stream = 12,
    canopen_date = 13,
    canopen_time = 14,
    complex_le = 15,
    complex_be = 16,
    string_bom = 17,
};

enum class ConversionType : std::uint8_t
{
    identity = 0,
    linear = 1,
    rational = 2,
    algebraic = 3,
    table_interpolated = 4,
    table = 5,
    value_range_to_value = 6,
    value_to_text = 7,
    range_to_text = 8,
    text_to_value = 9,
    text_to_text = 10,
    bitfield_text = 11,
};

enum class SourceType : std::uint8_t
{
    other = 0,
    ecu = 1,
    bus = 2,
    io = 3,
    tool = 4,
    user = 5,
};

enum class BusType : std::uint8_t
{
    none = 0,
    other = 1,
    can = 2,
    lin = 3,
    most = 4,
    flexray = 5,
    k_line = 6,
    ethernet = 7,
    usb = 8,
};

/// Human-readable names; "unknown" for values not defined above.
[[nodiscard]] MDF_API std::string_view to_string(ChannelType value) noexcept;
[[nodiscard]] MDF_API std::string_view to_string(SyncType value) noexcept;
[[nodiscard]] MDF_API std::string_view to_string(DataType value) noexcept;
[[nodiscard]] MDF_API std::string_view to_string(ConversionType value) noexcept;
[[nodiscard]] MDF_API std::string_view to_string(SourceType value) noexcept;
[[nodiscard]] MDF_API std::string_view to_string(BusType value) noexcept;

} // namespace mdf
