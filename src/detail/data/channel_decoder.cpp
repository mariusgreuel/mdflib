//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/data/channel_decoder.hpp"

#include <mdf/error.hpp>

#include "detail/util/endian.hpp"
#include "detail/util/float16.hpp"

#include <bit>
#include <cstring>
#include <format>

namespace mdf::detail {

namespace {

[[noreturn]] void Unsupported(const model::Channel& ch, std::string_view what)
{
    throw Error(errc::UnsupportedFeature, std::format("channel '{}': {} not supported yet", ch.name, what),
                ch.fileOffset);
}

[[noreturn]] void Invalid(const model::Channel& ch, std::string_view what)
{
    throw Error(errc::FormatError, std::format("channel '{}': {}", ch.name, what), ch.fileOffset);
}

} // namespace

ChannelDecoder::ChannelDecoder(const model::DataGroup& dg, const model::ChannelGroup& cg, const model::Channel& ch)
{
    const std::size_t rec_id = dg.recordIdSize;
    const std::size_t record_size = rec_id + cg.dataBytes + cg.invalidationBytes;
    m_bitCount = ch.bitCount;
    m_allInvalid = (ch.flags & 0x01U) != 0;
    m_hasInvalidationBit = (ch.flags & 0x02U) != 0;

    switch (ch.type) {
    case ChannelType::VirtualMaster:
    case ChannelType::VirtualData:
        m_class = ValueClass::Index;
        m_hasInvalidationBit = false;
        m_indexScale = ch.samplingRate > 0.0 ? ch.samplingRate : 1.0;
        return;
    case ChannelType::MaximumLength:
        m_maximumLength = true;
        break;
    case ChannelType::VariableLengthSize:
        m_vlsc = true;
        m_vlsd = true;
        break;
    case ChannelType::VariableLength:
        m_vlsd = true;
        break;
    case ChannelType::FixedLength:
    case ChannelType::Master:
    case ChannelType::Synchronization:
        break;
    default:
        Unsupported(ch, std::format("channel type {} is", static_cast<unsigned>(ch.type)));
    }

    switch (ch.dataType) {
    case DataType::UnsignedLe:
    case DataType::UnsignedBe:
        m_class = ValueClass::Unsigned;
        break;
    case DataType::SignedLe:
    case DataType::SignedBe:
        m_class = ValueClass::Signed;
        break;
    case DataType::FloatLe:
    case DataType::FloatBe:
        m_class = ValueClass::Float;
        break;
    case DataType::StringLatin1:
        m_class = ValueClass::Text;
        m_encoding = TextEncoding::Latin1;
        break;
    case DataType::StringUtf8:
        m_class = ValueClass::Text;
        m_encoding = TextEncoding::Utf8;
        break;
    case DataType::StringUtf16Le:
        m_class = ValueClass::Text;
        m_encoding = TextEncoding::Utf16Le;
        break;
    case DataType::StringUtf16Be:
        m_class = ValueClass::Text;
        m_encoding = TextEncoding::Utf16Be;
        break;
    case DataType::StringBom:
        m_class = ValueClass::Text;
        m_encoding = TextEncoding::Bom;
        break;
    case DataType::ByteArray:
    case DataType::MimeSample:
    case DataType::MimeStream:
    case DataType::CanOpenDate:
    case DataType::CanOpenTime:
    case DataType::ComplexLe:
    case DataType::ComplexBe:
        m_class = ValueClass::Bytes;
        break;
    default:
        Unsupported(ch, std::format("data type {} is", static_cast<unsigned>(ch.dataType)));
    }

    if (m_maximumLength && m_class != ValueClass::Text && m_class != ValueClass::Bytes) {
        Invalid(ch, "maximum length (MLSD) channels require a string or byte array data type");
    }
    if (m_vlsd && m_class != ValueClass::Text && m_class != ValueClass::Bytes) {
        m_class = ValueClass::Bytes; // numeric VLSD values: raw bytes only
    }

    if (ch.bitOffset > 7U) {
        Invalid(ch, std::format("invalid bit offset {}", ch.bitOffset));
    }
    const bool numeric_field = m_vlsd || m_class <= ValueClass::Float;
    if (numeric_field) {
        if (ch.bitCount == 0 || ch.bitCount > 64U) {
            Unsupported(ch, std::format("a numeric value of {} bits is", ch.bitCount));
        }
        if (m_class == ValueClass::Float && !m_vlsd && ch.bitCount != 16U && ch.bitCount != 32U && ch.bitCount != 64U) {
            Invalid(ch, std::format("invalid floating-point size of {} bits", ch.bitCount));
        }
        // VLSD offsets are always little-endian unsigned integers.
        const bool big = !m_vlsd && (ch.dataType == DataType::UnsignedBe || ch.dataType == DataType::SignedBe ||
                                     ch.dataType == DataType::FloatBe);
        m_layout = BitLayout{static_cast<std::uint32_t>(rec_id + ch.byteOffset), ch.bitOffset,
                             static_cast<std::uint8_t>(ch.bitCount), big ? std::endian::big : std::endian::little};
        if (m_layout.EndByte() > rec_id + cg.dataBytes) {
            Invalid(ch, "value lies outside the record");
        }
        m_fieldOffset = m_layout.byteOffset;
        m_fieldSize = m_layout.ByteCount();
        if (!m_vlsd && ch.bitOffset == 0) {
            const unsigned bits = ch.bitCount;
            switch (m_class) {
            case ValueClass::Unsigned:
                m_fast = bits == 8 ? Fast::U8 : bits == 16 ? Fast::U16 : bits == 32 ? Fast::U32 : bits == 64 ? Fast::U64 : Fast::None;
                break;
            case ValueClass::Signed:
                m_fast = bits == 8 ? Fast::I8 : bits == 16 ? Fast::I16 : bits == 32 ? Fast::I32 : bits == 64 ? Fast::I64 : Fast::None;
                break;
            case ValueClass::Float:
                m_fast = bits == 32 ? Fast::F32 : bits == 64 ? Fast::F64 : Fast::None;
                break;
            default:
                break;
            }
        }
    } else {
        if (ch.bitOffset != 0 || ch.bitCount % 8U != 0) {
            Invalid(ch, "string/byte array values must be byte aligned");
        }
        m_fieldOffset = rec_id + ch.byteOffset;
        m_fieldSize = ch.bitCount / 8U;
        if (m_fieldOffset + m_fieldSize > rec_id + cg.dataBytes) {
            Invalid(ch, "value lies outside the record");
        }
    }

    if (m_hasInvalidationBit && !m_allInvalid) {
        m_invalidByte = rec_id + cg.dataBytes + (ch.invalidationBitPos >> 3U);
        m_invalidMask = static_cast<std::uint8_t>(1U << (ch.invalidationBitPos & 7U));
        if (m_invalidByte >= record_size) {
            Invalid(ch, "invalidation bit lies outside the record");
        }
    }
}

std::uint64_t ChannelDecoder::RawUnsigned(const std::byte* record) const noexcept
{
    return ReadBits(record, m_layout);
}

std::int64_t ChannelDecoder::RawSigned(const std::byte* record) const noexcept
{
    return ReadSignedBits(record, m_layout);
}

double ChannelDecoder::Raw(const std::byte* record, std::uint64_t index) const noexcept
{
    switch (m_class) {
    case ValueClass::Unsigned:
        return static_cast<double>(ReadBits(record, m_layout));
    case ValueClass::Signed:
        return static_cast<double>(ReadSignedBits(record, m_layout));
    case ValueClass::Float: {
        const std::uint64_t bits = ReadBits(record, m_layout);
        if (m_bitCount == 64U) {
            return std::bit_cast<double>(bits);
        }
        if (m_bitCount == 32U) {
            return static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(bits)));
        }
        return HalfToDouble(static_cast<std::uint16_t>(bits));
    }
    case ValueClass::Index:
        return static_cast<double>(index) * m_indexScale;
    case ValueClass::Text:
    case ValueClass::Bytes:
        break;
    }
    return 0.0;
}

namespace {

template <typename T>
void LoadAll(const std::byte* p, std::size_t count, std::size_t stride, std::endian order, double* out) noexcept
{
    if (order == std::endian::native) {
        for (std::size_t i = 0; i < count; ++i, p += stride) {
            T v;
            std::memcpy(&v, p, sizeof(T));
            out[i] = static_cast<double>(v);
        }
    } else {
        for (std::size_t i = 0; i < count; ++i, p += stride) {
            out[i] = static_cast<double>(Load<T>(p, order));
        }
    }
}

} // namespace

void ChannelDecoder::RawBulk(const std::byte* records, std::size_t count, std::size_t stride, std::uint64_t first,
                             double* out) const noexcept
{
    const std::byte* p = records + m_layout.byteOffset;
    const auto order = m_layout.byteOrder;
    switch (m_fast) {
    case Fast::U8:
        LoadAll<std::uint8_t>(p, count, stride, order, out);
        return;
    case Fast::U16:
        LoadAll<std::uint16_t>(p, count, stride, order, out);
        return;
    case Fast::U32:
        LoadAll<std::uint32_t>(p, count, stride, order, out);
        return;
    case Fast::U64:
        LoadAll<std::uint64_t>(p, count, stride, order, out);
        return;
    case Fast::I8:
        LoadAll<std::int8_t>(p, count, stride, order, out);
        return;
    case Fast::I16:
        LoadAll<std::int16_t>(p, count, stride, order, out);
        return;
    case Fast::I32:
        LoadAll<std::int32_t>(p, count, stride, order, out);
        return;
    case Fast::I64:
        LoadAll<std::int64_t>(p, count, stride, order, out);
        return;
    case Fast::F32:
        LoadAll<float>(p, count, stride, order, out);
        return;
    case Fast::F64:
        LoadAll<double>(p, count, stride, order, out);
        return;
    case Fast::None:
        break;
    }
    if (m_class == ValueClass::Index) {
        for (std::size_t i = 0; i < count; ++i) {
            out[i] = static_cast<double>(first + i) * m_indexScale;
        }
        return;
    }
    for (std::size_t i = 0; i < count; ++i) {
        out[i] = Raw(records + i * stride, first + i);
    }
}

std::span<const std::byte> ChannelDecoder::FieldBytes(const std::byte* record) const noexcept
{
    return {record + m_fieldOffset, m_fieldSize};
}

std::uint64_t ChannelDecoder::SignalDataOffset(const std::byte* record) const noexcept
{
    return ReadBits(record, m_layout);
}

bool ChannelDecoder::IsInvalid(const std::byte* record) const noexcept
{
    if (m_allInvalid) {
        return true;
    }
    if (!m_hasInvalidationBit) {
        return false;
    }
    return (static_cast<std::uint8_t>(record[m_invalidByte]) & m_invalidMask) != 0;
}

} // namespace mdf::detail
