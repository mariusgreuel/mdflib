//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <mdf/export.hpp>

#include <cstdint>
#include <limits>
#include <string_view>

namespace mdf {

/// How a file is accessed for reading.
enum class IoMode
{
    Automatic,    ///< Memory-map on 64-bit platforms, buffered I/O otherwise or on failure
    MemoryMapped, ///< Always memory-map; fail if not possible
    Buffered,     ///< Buffered I/O via the C++ standard library only
};

/// MDF format version as stored in the file, e.g. 430 for "4.30".
/// (Accessors avoid the names major/minor, which are macros on some platforms.)
struct Version
{
    std::uint16_t number = 0;

    [[nodiscard]] constexpr unsigned MajorNumber() const noexcept { return number / 100U; }
    [[nodiscard]] constexpr unsigned MinorNumber() const noexcept { return number % 100U; }

    friend constexpr bool operator==(Version, Version) noexcept = default;
    friend constexpr auto operator<=>(Version, Version) noexcept = default;
};

/// Samples [first, first + count) of a channel group. Ranges are clipped to
/// the samples available; the default range covers all samples.
struct SampleRange
{
    std::uint64_t first = 0;
    std::uint64_t count = std::numeric_limits<std::uint64_t>::max();
};

// The enumerations below use the numeric values of the MDF 4 specification.
// Files written by future versions may contain values not listed here; they
// are preserved as-is (the underlying type can hold any value).

enum class ChannelType : std::uint8_t
{
    FixedLength = 0,
    VariableLength = 1, ///< VLSD
    Master = 2,
    VirtualMaster = 3,
    Synchronization = 4,
    MaximumLength = 5, ///< MLSD
    VirtualData = 6,
    VariableLengthSize = 7, ///< VLSC (MDF 4.3)
};

enum class SyncType : std::uint8_t
{
    None = 0,
    Time = 1,
    Angle = 2,
    Distance = 3,
    Index = 4,
};

enum class DataType : std::uint8_t
{
    UnsignedLe = 0,
    UnsignedBe = 1,
    SignedLe = 2,
    SignedBe = 3,
    FloatLe = 4,
    FloatBe = 5,
    StringLatin1 = 6,
    StringUtf8 = 7,
    StringUtf16Le = 8,
    StringUtf16Be = 9,
    ByteArray = 10,
    MimeSample = 11,
    MimeStream = 12,
    CanOpenDate = 13,
    CanOpenTime = 14,
    ComplexLe = 15,
    ComplexBe = 16,
    StringBom = 17,
};

enum class ConversionType : std::uint8_t
{
    Identity = 0,
    Linear = 1,
    Rational = 2,
    Algebraic = 3,
    TableInterpolated = 4,
    Table = 5,
    ValueRangeToValue = 6,
    ValueToText = 7,
    RangeToText = 8,
    TextToValue = 9,
    TextToText = 10,
    BitfieldText = 11,
    // MDF 3 only (values outside the MDF 4 range). Values() holds P1..P6 / P1..P7.
    Polynomial = 128,  ///< (P2 - P4 (x - P5 - P6)) / (P3 (x - P5 - P6) - P1)
    Exponential = 129, ///< ln(((x - P7) P6 - P3) / P1) / P2, or ln((P3 / (x - P7) - P6) / P4) / P5 if P1 = 0
    Logarithmic = 130, ///< exp(((x - P7) P6 - P3) / P1) / P2, or exp((P3 / (x - P7) - P6) / P4) / P5 if P1 = 0
};

enum class SourceType : std::uint8_t
{
    Other = 0,
    Ecu = 1,
    Bus = 2,
    Io = 3,
    Tool = 4,
    User = 5,
};

enum class BusType : std::uint8_t
{
    None = 0,
    Other = 1,
    Can = 2,
    Lin = 3,
    Most = 4,
    FlexRay = 5,
    KLine = 6,
    Ethernet = 7,
    Usb = 8,
};

/// Semantics of a channel array (ca_type).
enum class ArrayType : std::uint8_t
{
    Array = 0,
    ScalingAxis = 1,
    LookUp = 2,
    IntervalAxis = 3,
    ClassificationResult = 4,
};

/// Where the elements of a channel array are stored (ca_storage).
enum class ArrayStorage : std::uint8_t
{
    CnTemplate = 0, ///< all elements in the same record
    CgTemplate = 1, ///< one record ID per element, in an unsorted data group
    DgTemplate = 2, ///< one data block per element
    /// MDF 3 channel dependency (CDBLOCK): every element is a channel of its own.
    ChannelReferences = 255,
};

/// Storage layout of a channel group written by mdf::Writer.
enum class DataLayout : std::uint8_t
{
    Row,    ///< one record with all channels per sample (DT blocks)
    Column, ///< one channel group per channel, linked by remote masters (LD/DV/DI blocks, MDF 4.20+)
};

/// Human-readable names; "unknown" for values not defined above.
[[nodiscard]] MDF_API std::string_view ToString(ChannelType value) noexcept;
[[nodiscard]] MDF_API std::string_view ToString(SyncType value) noexcept;
[[nodiscard]] MDF_API std::string_view ToString(DataType value) noexcept;
[[nodiscard]] MDF_API std::string_view ToString(ConversionType value) noexcept;
[[nodiscard]] MDF_API std::string_view ToString(SourceType value) noexcept;
[[nodiscard]] MDF_API std::string_view ToString(BusType value) noexcept;
[[nodiscard]] MDF_API std::string_view ToString(ArrayType value) noexcept;
[[nodiscard]] MDF_API std::string_view ToString(ArrayStorage value) noexcept;

} // namespace mdf
