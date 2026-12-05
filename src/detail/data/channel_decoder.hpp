//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Decoding of a channel's value from a record (ASAM MDF 4.3 section 6.26.5).

#include "detail/data/bit_field.hpp"
#include "detail/model/model.hpp"
#include "detail/util/text.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace mdf::detail {

enum class ValueClass : std::uint8_t
{
    Unsigned, ///< unsigned integer (raw value exact up to 2^53 as double)
    Signed,   ///< signed integer
    Float,    ///< IEEE 754 half/single/double
    Index,    ///< virtual channel: raw value = sample index
    Text,     ///< string (fixed length in record, or VLSD)
    Bytes,    ///< byte array, MIME, CANopen, complex: raw bytes only
};

class ChannelDecoder
{
public:
    /// Validates the channel layout against its record. Throws mdf::Error:
    /// errc::UnsupportedFeature for channel/data types that cannot be decoded
    /// yet, errc::FormatError if the value lies outside the record.
    ChannelDecoder(const model::DataGroup& dg, const model::ChannelGroup& cg, const model::Channel& ch);

    [[nodiscard]] ValueClass Class() const noexcept { return m_class; }
    [[nodiscard]] bool IsNumeric() const noexcept { return m_class <= ValueClass::Index; }
    /// Integer input for conversion range semantics.
    [[nodiscard]] bool IsInteger() const noexcept { return m_class != ValueClass::Float; }
    /// Value stored in signal data (SD, or VD for VLSC); the record holds its offset.
    [[nodiscard]] bool IsVlsd() const noexcept { return m_vlsd; }
    /// VLSC: the value's size comes from a size channel.
    [[nodiscard]] bool IsVlsc() const noexcept { return m_vlsc; }
    /// MLSD: only the first n bytes of the field are used (n from a size channel).
    [[nodiscard]] bool IsMaximumLength() const noexcept { return m_maximumLength; }
    [[nodiscard]] TextEncoding Encoding() const noexcept { return m_encoding; }
    /// Virtual channels: raw value = sample index * IndexScale().
    [[nodiscard]] double IndexScale() const noexcept { return m_indexScale; }

    /// Numeric raw value. Precondition: IsNumeric().
    [[nodiscard]] double Raw(const std::byte* record, std::uint64_t index) const noexcept;
    /// Raw values of `count` records `stride` bytes apart; the first has sample
    /// index `first`. Same result as Raw() per record, with fast paths for
    /// byte-aligned 8/16/32/64-bit values. Precondition: IsNumeric().
    void RawBulk(const std::byte* records, std::size_t count, std::size_t stride, std::uint64_t first,
                 double* out) const noexcept;
    [[nodiscard]] std::uint64_t RawUnsigned(const std::byte* record) const noexcept;
    [[nodiscard]] std::int64_t RawSigned(const std::byte* record) const noexcept;

    /// Value bytes in the record: the fixed-length value (Text/Bytes), the
    /// bytes holding a numeric value or VLSD offset; empty for virtual channels.
    [[nodiscard]] std::span<const std::byte> FieldBytes(const std::byte* record) const noexcept;
    /// Offset into the signal data (VLSD only).
    [[nodiscard]] std::uint64_t SignalDataOffset(const std::byte* record) const noexcept;

    [[nodiscard]] bool IsInvalid(const std::byte* record) const noexcept;
    /// False if IsInvalid() is false for every record.
    [[nodiscard]] bool HasInvalidation() const noexcept { return m_allInvalid || m_hasInvalidationBit; }

private:
    /// Byte-aligned values of a natural size, loaded directly.
    enum class Fast : std::uint8_t
    {
        None,
        U8,
        U16,
        U32,
        U64,
        I8,
        I16,
        I32,
        I64,
        F32,
        F64,
    };

    ValueClass m_class = ValueClass::Unsigned;
    Fast m_fast = Fast::None;
    TextEncoding m_encoding = TextEncoding::Utf8;
    bool m_vlsd = false;
    bool m_vlsc = false;
    bool m_maximumLength = false;
    bool m_allInvalid = false;
    bool m_hasInvalidationBit = false;
    std::uint32_t m_bitCount = 0;
    double m_indexScale = 1.0;     ///< virtual channels: raw = index * scale
    BitLayout m_layout;           ///< relative to the record start (record ID included)
    std::size_t m_fieldOffset = 0; ///< byte offset of FieldBytes in the record
    std::size_t m_fieldSize = 0;
    std::size_t m_invalidByte = 0; ///< byte holding the invalidation bit
    std::uint8_t m_invalidMask = 0;
};

} // namespace mdf::detail
