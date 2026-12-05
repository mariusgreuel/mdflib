//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/mdf4/writer.hpp"

#include <mdf/error.hpp>
#include <mdf/version.hpp>

#include "detail/codec/codec.hpp"
#include "detail/conv/formula.hpp"
#include "detail/util/byte_writer.hpp"
#include "detail/util/cancellation.hpp"
#include "detail/util/float16.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>

namespace mdf::detail {

namespace {

constexpr std::uint64_t hd_offset = 64;
constexpr std::size_t hd_link_count = 6;
constexpr std::size_t block_header_size = 24;
constexpr std::size_t dz_header_size = 24;

[[noreturn]] void Invalid(std::string_view message)
{
    throw Error(errc::InvalidArgument, std::string(message));
}

std::string EscapeXml(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        case '\'':
            out += "&apos;";
            break;
        default:
            out += c;
        }
    }
    return out;
}

std::uint16_t RequiredVersion(CompressionAlgorithm algorithm) noexcept
{
    switch (algorithm) {
    case CompressionAlgorithm::None:
        return 400;
    case CompressionAlgorithm::Deflate:
        return 410; // DZ/HL blocks were introduced in MDF 4.1
    case CompressionAlgorithm::Zstd:
    case CompressionAlgorithm::Lz4:
        return 430;
    }
    return 430;
}

ZipType ToZipType(CompressionAlgorithm algorithm, bool transposed) noexcept
{
    switch (algorithm) {
    case CompressionAlgorithm::Zstd:
        return transposed ? ZipType::TransposedZstd : ZipType::Zstd;
    case CompressionAlgorithm::Lz4:
        return transposed ? ZipType::TransposedLz4 : ZipType::Lz4;
    default:
        return transposed ? ZipType::TransposedDeflate : ZipType::Deflate;
    }
}

std::int64_t NowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::uint64_t MaxUnsigned(unsigned bits) noexcept
{
    return bits >= 64U ? std::numeric_limits<std::uint64_t>::max() : (std::uint64_t{1} << bits) - 1U;
}

std::int64_t MinSigned(unsigned bits) noexcept
{
    return bits >= 64U ? std::numeric_limits<std::int64_t>::min() : -(std::int64_t{1} << (bits - 1U));
}

std::int64_t MaxSigned(unsigned bits) noexcept
{
    return bits >= 64U ? std::numeric_limits<std::int64_t>::max() : (std::int64_t{1} << (bits - 1U)) - 1;
}

std::uint64_t SaturateUnsigned(double v, unsigned bits) noexcept
{
    if (!(v > 0.0)) { // negative or NaN
        return 0;
    }
    const double r = std::round(v);
    const std::uint64_t max = MaxUnsigned(bits);
    if (r >= static_cast<double>(max)) {
        return max;
    }
    return static_cast<std::uint64_t>(r);
}

std::int64_t SaturateSigned(double v, unsigned bits) noexcept
{
    if (std::isnan(v)) {
        return 0;
    }
    const double r = std::round(v);
    if (r <= static_cast<double>(MinSigned(bits))) {
        return MinSigned(bits);
    }
    if (r >= static_cast<double>(MaxSigned(bits))) {
        return MaxSigned(bits);
    }
    return static_cast<std::int64_t>(r);
}

void ValidateConversion(const ConversionSpec& cc)
{
    const std::size_t nv = cc.values.size();
    const std::size_t nt = cc.texts.size();
    bool ok = true;
    switch (cc.type) {
    case ConversionType::Identity:
        ok = nv == 0 && nt == 0;
        break;
    case ConversionType::Linear:
        ok = nv == 2 && nt == 0;
        break;
    case ConversionType::Rational:
        ok = nv == 6 && nt == 0;
        break;
    case ConversionType::Algebraic:
        if (cc.formula.empty()) {
            Invalid("algebraic conversion requires a formula");
        }
        try {
            (void)Formula::Parse(cc.formula);
        } catch (const Error& e) {
            Invalid(e.what());
        }
        break;
    case ConversionType::TableInterpolated:
    case ConversionType::Table:
        ok = nv >= 2 && nv % 2 == 0 && nt == 0;
        break;
    case ConversionType::ValueRangeToValue:
        ok = nv % 3 == 1 && nt == 0;
        break;
    case ConversionType::ValueToText:
        ok = nt == nv + 1;
        break;
    case ConversionType::RangeToText:
        ok = nv % 2 == 0 && nt == nv / 2 + 1;
        break;
    case ConversionType::TextToValue:
        ok = nv == nt + 1;
        break;
    case ConversionType::TextToText:
        ok = nv == 0 && nt % 2 == 1;
        break;
    default:
        Invalid(std::format("conversion type {} is not supported by the writer", ToString(cc.type)));
    }
    if (!ok) {
        Invalid(
            std::format("invalid number of values ({}) or texts ({}) for a {} conversion", nv, nt, ToString(cc.type)));
    }
}

} // namespace

// --- BlockStream ------------------------------------------------------------------

BlockStream::BlockStream(WriterImpl& writer, const char* type, std::size_t transpose_columns)
    : m_writer(&writer), m_type(type), m_columns(transpose_columns)
{}

void BlockStream::Append(std::span<const std::byte> data)
{
    const std::size_t block_size = m_writer->Options().blockSize;
    if (!m_buffer.empty() && m_buffer.size() + data.size() > block_size) {
        Flush();
    }
    if (m_buffer.capacity() == 0) {
        m_buffer.reserve(std::min<std::size_t>(block_size, std::size_t{16} << 20U));
    }
    m_buffer.insert(m_buffer.end(), data.begin(), data.end());
    m_total += data.size();
}

void BlockStream::Flush()
{
    if (m_buffer.empty()) {
        return;
    }
    if (m_writer->IsMdf3()) {
        FlushMdf3();
        return;
    }
    m_blocks.push_back(m_writer->WriteDataBlock(m_type, m_buffer, m_columns));
    m_buffer.clear();
}

std::uint64_t BlockStream::WriteLink()
{
    if (m_writer->IsMdf3()) {
        return WriteLinkMdf3();
    }
    Flush();
    if (m_blocks.empty()) {
        return 0;
    }
    if (m_blocks.size() == 1) {
        return m_blocks.front().offset;
    }

    std::vector<std::uint64_t> links{0};
    std::vector<std::byte> data;
    ByteWriter w(data);
    w.U8(0); // dl_flags: offset list
    w.Zeros(3);
    w.U32(static_cast<std::uint32_t>(m_blocks.size()));
    std::uint64_t logical = 0;
    bool compressed = false;
    for (const auto& b : m_blocks) {
        links.push_back(b.offset);
        w.U64(logical);
        logical += b.size;
        compressed = compressed || b.compressed;
    }
    const std::uint64_t dl = m_writer->WriteBlock("DL", links, data);
    if (!compressed) {
        return dl;
    }
    std::vector<std::byte> hl;
    ByteWriter h(hl);
    h.U16(0);
    h.U8(m_writer->ListZipType(m_columns > 1));
    h.Zeros(5);
    const std::uint64_t hl_links[] = {dl};
    return m_writer->WriteBlock("HL", hl_links, hl);
}

// --- ColumnStream ---------------------------------------------------------------

ColumnStream::ColumnStream(WriterImpl& writer, std::uint32_t data_bytes, std::uint32_t inval_bytes)
    : m_writer(&writer), m_dataBytes(data_bytes), m_invalBytes(inval_bytes)
{}

void ColumnStream::Append(std::span<const std::byte> values, std::span<const std::byte> inval, std::uint64_t hint)
{
    const std::size_t block_size = m_writer->Options().blockSize;
    if (!m_values.empty() && m_values.size() + values.size() > block_size) {
        Flush();
    }
    if (m_values.empty() && m_inval.empty()) {
        m_bufferFirst = m_records;
        m_bufferHint = hint;
        m_values.reserve(std::min<std::size_t>(block_size, std::size_t{16} << 20U));
    }
    m_values.insert(m_values.end(), values.begin(), values.end());
    m_inval.insert(m_inval.end(), inval.begin(), inval.end());
    for (const auto b : inval) {
        m_anyInvalid = m_anyInvalid || b != std::byte{0};
    }
    ++m_records;
}

void ColumnStream::Flush()
{
    if (m_records == m_bufferFirst) {
        return;
    }
    Block block;
    block.firstSample = m_bufferFirst;
    block.hint = m_bufferHint;
    const auto v = m_writer->WriteDataBlock("DV", m_values, m_dataBytes);
    block.values = v.offset;
    block.compressedValues = v.compressed;
    if (m_anyInvalid) {
        const auto i = m_writer->WriteDataBlock("DI", m_inval, m_invalBytes);
        block.inval = i.offset;
        block.compressedInval = i.compressed;
    }
    m_blocks.push_back(block);
    m_values.clear();
    m_inval.clear();
    m_anyInvalid = false;
    m_bufferFirst = m_records;
}

std::uint64_t ColumnStream::WriteLink(bool time_values)
{
    Flush();
    if (m_blocks.empty()) {
        return 0;
    }
    const bool inval = m_invalBytes != 0;
    std::vector<std::uint64_t> links{0};
    bool compressed_values = false;
    bool compressed_inval = false;
    for (const auto& b : m_blocks) {
        links.push_back(b.values);
        compressed_values = compressed_values || b.compressedValues;
    }
    if (inval) {
        for (const auto& b : m_blocks) {
            links.push_back(b.inval);
            compressed_inval = compressed_inval || b.compressedInval;
        }
    }
    std::uint8_t flags = time_values ? 0x02U : 0x00U; // bit 0 clear: sample offsets
    std::uint8_t zip_info = 0;
    std::uint8_t zip_info_inval = 0;
    if (m_writer->FileVersion().number >= 430) {
        flags |= 0x80U; // zip info valid
        zip_info = compressed_values ? m_writer->ListZipType(m_dataBytes > 1) : 0xFFU;
        zip_info_inval = compressed_inval ? m_writer->ListZipType(m_invalBytes > 1) : 0xFFU;
    }
    std::vector<std::byte> data;
    ByteWriter w(data);
    w.U8(flags);
    w.U8(zip_info);
    w.U8(zip_info_inval);
    w.U8(inval ? 0x80U : 0x00U); // ld_flags_ext: invalid data present
    w.U32(static_cast<std::uint32_t>(m_blocks.size()));
    for (const auto& b : m_blocks) {
        w.U64(b.firstSample);
    }
    if (time_values) {
        for (const auto& b : m_blocks) {
            w.U64(b.hint);
        }
    }
    return m_writer->WriteBlock("LD", links, data);
}

// --- WriterGroup --------------------------------------------------------------

WriterGroup::WriterGroup(WriterImpl& writer, std::string name, std::string comment, DataLayout layout)
    : m_writer(&writer), m_name(std::move(name)), m_comment(std::move(comment)), m_layout(layout)
{}

WriterChannel& WriterGroup::Channel(std::size_t index)
{
    if (index >= m_channels.size()) {
        throw Error(errc::OutOfRange,
                    std::format("channel index {} out of range (count {})", index, m_channels.size()));
    }
    return m_channels[index];
}

std::size_t WriterGroup::AddChannel(const ChannelSpec& spec)
{
    m_writer->CheckWritable();
    if (m_data || !m_columns.empty()) {
        Invalid("channels must be added before the first record");
    }
    if (spec.name.empty()) {
        Invalid("channel name must not be empty");
    }
    const bool mdf3 = m_writer->IsMdf3();
    if (mdf3) {
        ValidateMdf3Channel(spec, m_writer->FileVersion().number);
    } else if (spec.conversion) {
        ValidateConversion(*spec.conversion);
    }

    WriterChannel ch;
    ch.spec = spec;
    const auto fail = [&](std::string_view what) { Invalid(std::format("channel '{}': {}", spec.name, what)); };

    switch (spec.type) {
    case ChannelType::VirtualMaster:
    case ChannelType::VirtualData:
        if (spec.dataType != DataType::UnsignedLe || spec.bitCount != 0) {
            fail("virtual channels require data type unsigned_le and bit count 0");
        }
        ch.isVirtual = true;
        ch.valueClass = ValueClass::Index;
        break;
    case ChannelType::FixedLength:
    case ChannelType::Master:
    case ChannelType::Synchronization:
    case ChannelType::VariableLength:
        break;
    default:
        fail(std::format("channel type {} is not supported by the writer", ToString(spec.type)));
    }

    if (!ch.isVirtual) {
        switch (spec.dataType) {
        case DataType::UnsignedLe:
        case DataType::UnsignedBe:
            ch.valueClass = ValueClass::Unsigned;
            break;
        case DataType::SignedLe:
        case DataType::SignedBe:
            ch.valueClass = ValueClass::Signed;
            break;
        case DataType::FloatLe:
        case DataType::FloatBe:
            ch.valueClass = ValueClass::Float;
            break;
        case DataType::StringLatin1:
            ch.valueClass = ValueClass::Text;
            ch.encoding = TextEncoding::Latin1;
            break;
        case DataType::StringUtf8:
            ch.valueClass = ValueClass::Text;
            ch.encoding = TextEncoding::Utf8;
            break;
        case DataType::StringUtf16Le:
            ch.valueClass = ValueClass::Text;
            ch.encoding = TextEncoding::Utf16Le;
            break;
        case DataType::StringUtf16Be:
            ch.valueClass = ValueClass::Text;
            ch.encoding = TextEncoding::Utf16Be;
            break;
        case DataType::StringBom:
            ch.valueClass = ValueClass::Text;
            ch.encoding = TextEncoding::Bom;
            break;
        case DataType::ByteArray:
        case DataType::MimeSample:
        case DataType::MimeStream:
        case DataType::CanOpenDate:
        case DataType::CanOpenTime:
        case DataType::ComplexLe:
        case DataType::ComplexBe:
            ch.valueClass = ValueClass::Bytes;
            break;
        default:
            fail("unknown data type");
        }
    }

    const bool big_endian = spec.dataType == DataType::UnsignedBe || spec.dataType == DataType::SignedBe ||
                            spec.dataType == DataType::FloatBe;
    if (ch.isVirtual) {
        ch.fieldSize = 0;
    } else if (ch.valueClass <= ValueClass::Float) {
        if (spec.type == ChannelType::VariableLength) {
            fail("numeric values cannot be stored as variable length data");
        }
        if (ch.valueClass == ValueClass::Float ? (spec.bitCount != 16 && spec.bitCount != 32 && spec.bitCount != 64)
                                               : (spec.bitCount == 0 || spec.bitCount > 64)) {
            fail(std::format("invalid bit count {}", spec.bitCount));
        }
        ch.storedBitCount = spec.bitCount;
        ch.fieldSize = (spec.bitCount + 7U) / 8U;
    } else if (spec.bitCount == 0 || spec.type == ChannelType::VariableLength) {
        if (spec.bitCount != 0) {
            fail("variable length channels require bit count 0");
        }
        ch.vlsd = true;
        ch.spec.type = ChannelType::VariableLength;
        ch.storedBitCount = 64; // offset into the signal data
        ch.fieldSize = 8;
        ch.signalData = std::make_unique<BlockStream>(*m_writer, "SD", 0);
    } else {
        if (spec.bitCount % 8U != 0) {
            fail("string and byte array sizes must be a multiple of 8 bits");
        }
        ch.storedBitCount = spec.bitCount;
        ch.fieldSize = spec.bitCount / 8U;
    }

    ch.byteOffset = m_dataBytes;
    m_dataBytes += static_cast<std::uint32_t>(ch.fieldSize);
    ch.layout = BitLayout{ch.byteOffset, 0, static_cast<std::uint8_t>(ch.vlsd ? 64U : std::min(ch.storedBitCount, 64U)),
                          big_endian ? std::endian::big : std::endian::little};
    if (spec.hasInvalidationBit && !ch.isVirtual) {
        ch.invalidationBit = static_cast<std::int32_t>(m_invalidationBits++);
    }
    if (mdf3) {
        if (ch.valueClass == ValueClass::Text) {
            ch.encoding = TextEncoding::Latin1; // MDF 3 has a single string type
            ch.spec.dataType = DataType::StringLatin1;
        }
        if (m_dataBytes > mdf3_max_record_size) {
            m_dataBytes -= static_cast<std::uint32_t>(ch.fieldSize);
            fail(std::format("MDF 3 records are limited to {} bytes", mdf3_max_record_size));
        }
    }
    m_channels.push_back(std::move(ch));
    return m_channels.size() - 1U;
}

void WriterGroup::StartRecords()
{
    if (!m_data && m_columns.empty()) {
        const std::size_t record_size = m_dataBytes + (m_invalidationBits + 7U) / 8U;
        m_record.assign(record_size, std::byte{0});
        if (m_layout == DataLayout::Column) {
            StartColumns();
        } else {
            m_data = std::make_unique<BlockStream>(*m_writer, "DT", record_size);
        }
    }
}

void WriterGroup::StartColumns()
{
    // Main column: master and virtual channels (at least one stored channel if
    // there is one); every other channel gets a column of its own.
    Column main;
    std::vector<std::size_t> others;
    std::uint32_t main_bytes = 0;
    for (std::size_t i = 0; i < m_channels.size(); ++i) {
        const auto& ch = m_channels[i];
        const bool master = ch.spec.type == ChannelType::Master || ch.spec.type == ChannelType::VirtualMaster;
        if (master || ch.isVirtual) {
            main.channels.push_back(i);
            main_bytes += static_cast<std::uint32_t>(ch.fieldSize);
        } else {
            others.push_back(i);
        }
    }
    if (main_bytes == 0 && !others.empty()) {
        main.channels.insert(main.channels.begin(), others.front());
        others.erase(others.begin());
    }
    for (std::size_t i = 0; i < m_channels.size() && !m_timeMaster; ++i) {
        const auto& spec = m_channels[i].spec;
        if (spec.syncType == SyncType::Time &&
            (spec.type == ChannelType::Master || spec.type == ChannelType::VirtualMaster)) {
            m_timeMaster = i;
        }
    }
    m_columns.push_back(std::move(main));
    for (const auto i : others) {
        Column column;
        column.channels.push_back(i);
        m_columns.push_back(std::move(column));
    }
    for (auto& column : m_columns) {
        for (const auto i : column.channels) {
            const auto& ch = m_channels[i];
            column.byteOffsets.push_back(column.dataBytes);
            column.dataBytes += static_cast<std::uint32_t>(ch.fieldSize);
            column.invalidBits.push_back(ch.invalidationBit >= 0 ? static_cast<std::int32_t>(column.invalBits++) : -1);
        }
        const std::uint32_t inval_bytes = (column.invalBits + 7U) / 8U;
        column.values.assign(column.dataBytes, std::byte{0});
        column.inval.assign(inval_bytes, std::byte{0});
        column.stream = std::make_unique<ColumnStream>(*m_writer, column.dataBytes, inval_bytes);
    }
}

void WriterGroup::AppendColumns()
{
    std::uint64_t hint = 0;
    if (m_timeMaster) {
        const auto& ch = m_channels[*m_timeMaster];
            if (ch.isVirtual) {
                hint = m_records; // raw value of a virtual master: the record index
            } else {
                const std::uint64_t bits = ReadBits(m_record.data(), ch.layout);
                switch (ch.valueClass) {
                case ValueClass::Float:
                    hint = ch.storedBitCount == 64 ? bits
                           : ch.storedBitCount == 32
                               ? std::bit_cast<std::uint64_t>(
                                     static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(bits))))
                               : std::bit_cast<std::uint64_t>(HalfToDouble(static_cast<std::uint16_t>(bits)));
                    break;
                case ValueClass::Signed:
                    hint = static_cast<std::uint64_t>(ReadSignedBits(m_record.data(), ch.layout));
                    break;
                default:
                    hint = bits;
                    break;
                }
            }
    }
    for (auto& column : m_columns) {
        if (column.dataBytes == 0) {
            continue; // virtual channels only: no data
        }
        std::fill(column.inval.begin(), column.inval.end(), std::byte{0});
        for (std::size_t k = 0; k < column.channels.size(); ++k) {
            const auto& ch = m_channels[column.channels[k]];
            if (ch.fieldSize != 0) {
                std::memcpy(column.values.data() + column.byteOffsets[k], m_record.data() + ch.byteOffset,
                            ch.fieldSize);
            }
            if (column.invalidBits[k] >= 0) {
                const auto row_bit = static_cast<std::uint32_t>(ch.invalidationBit);
                const bool invalid = (m_record[m_dataBytes + row_bit / 8U] & static_cast<std::byte>(1U << (row_bit % 8U))) !=
                                     std::byte{0};
                if (invalid) {
                    const auto bit = static_cast<std::uint32_t>(column.invalidBits[k]);
                    column.inval[bit / 8U] |= static_cast<std::byte>(1U << (bit % 8U));
                }
            }
        }
        column.stream->Append(column.values, column.inval, hint);
    }
}

void WriterGroup::StoreBits(WriterChannel& ch, std::uint64_t bits)
{
    const auto& layout = ch.layout;
    std::byte* p = m_record.data() + layout.byteOffset;
    if (layout.bitOffset == 0) { // fast path: whole bytes (the writer aligns every value)
        switch (layout.bitCount) {
        case 8:
            *p = static_cast<std::byte>(bits);
            return;
        case 16:
            Store<std::uint16_t>(p, static_cast<std::uint16_t>(bits), layout.byteOrder);
            return;
        case 32:
            Store<std::uint32_t>(p, static_cast<std::uint32_t>(bits), layout.byteOrder);
            return;
        case 64:
            Store<std::uint64_t>(p, bits, layout.byteOrder);
            return;
        default:
            break;
        }
    }
    WriteBits(m_record.data(), layout, bits);
}

void WriterGroup::SetValue(std::size_t channel, double raw)
{
    m_writer->CheckWritable();
    StartRecords();
    auto& ch = Channel(channel);
    const unsigned bits = ch.storedBitCount;
    switch (ch.valueClass) {
    case ValueClass::Unsigned:
        StoreBits(ch, SaturateUnsigned(raw, bits));
        break;
    case ValueClass::Signed:
        StoreBits(ch, static_cast<std::uint64_t>(SaturateSigned(raw, bits)));
        break;
    case ValueClass::Float:
        if (bits == 64) {
            StoreBits(ch, std::bit_cast<std::uint64_t>(raw));
        } else if (bits == 32) {
            StoreBits(ch, std::bit_cast<std::uint32_t>(static_cast<float>(raw)));
        } else {
            StoreBits(ch, DoubleToHalf(raw));
        }
        break;
    case ValueClass::Index:
        Invalid(std::format("channel '{}' is virtual and stores no values", ch.spec.name));
    case ValueClass::Text:
    case ValueClass::Bytes:
        Invalid(std::format("channel '{}' is not numeric", ch.spec.name));
    }
}

void WriterGroup::SetInteger(std::size_t channel, std::int64_t raw)
{
    m_writer->CheckWritable();
    StartRecords();
    auto& ch = Channel(channel);
    const unsigned bits = ch.storedBitCount;
    if (ch.valueClass == ValueClass::Unsigned) {
        StoreBits(ch, raw < 0 ? 0U : std::min(static_cast<std::uint64_t>(raw), MaxUnsigned(bits)));
    } else if (ch.valueClass == ValueClass::Signed) {
        StoreBits(ch, static_cast<std::uint64_t>(std::clamp(raw, MinSigned(bits), MaxSigned(bits))));
    } else {
        SetValue(channel, static_cast<double>(raw));
    }
}

void WriterGroup::SetUnsigned(std::size_t channel, std::uint64_t raw)
{
    m_writer->CheckWritable();
    StartRecords();
    auto& ch = Channel(channel);
    const unsigned bits = ch.storedBitCount;
    if (ch.valueClass == ValueClass::Unsigned) {
        StoreBits(ch, std::min(raw, MaxUnsigned(bits)));
    } else if (ch.valueClass == ValueClass::Signed) {
        StoreBits(ch, static_cast<std::uint64_t>(std::min(raw, static_cast<std::uint64_t>(MaxSigned(bits)))));
    } else {
        SetValue(channel, static_cast<double>(raw));
    }
}

void WriterGroup::SetText(std::size_t channel, std::string_view utf8)
{
    m_writer->CheckWritable();
    StartRecords();
    auto& ch = Channel(channel);
    if (ch.valueClass != ValueClass::Text) {
        Invalid(std::format("channel '{}' is not a string channel", ch.spec.name));
    }
    auto encoded = EncodeText(utf8, ch.encoding);
    if (ch.vlsd) {
        ch.vlsdValue = std::move(encoded);
        return;
    }
    const std::size_t n = TruncatedLength(encoded, ch.fieldSize, ch.encoding);
    std::byte* field = m_record.data() + ch.byteOffset;
    std::memcpy(field, encoded.data(), n);
    std::memset(field + n, 0, ch.fieldSize - n);
}

void WriterGroup::SetBytes(std::size_t channel, std::span<const std::byte> bytes)
{
    m_writer->CheckWritable();
    StartRecords();
    auto& ch = Channel(channel);
    if (ch.valueClass != ValueClass::Bytes) {
        Invalid(std::format("channel '{}' is not a byte array channel", ch.spec.name));
    }
    if (ch.vlsd) {
        ch.vlsdValue.assign(bytes.begin(), bytes.end());
        return;
    }
    const std::size_t n = std::min(bytes.size(), ch.fieldSize);
    std::byte* field = m_record.data() + ch.byteOffset;
    if (n != 0) {
        std::memcpy(field, bytes.data(), n);
    }
    std::memset(field + n, 0, ch.fieldSize - n);
}

void WriterGroup::SetInvalid(std::size_t channel, bool invalid)
{
    m_writer->CheckWritable();
    StartRecords();
    auto& ch = Channel(channel);
    if (ch.invalidationBit < 0) {
        Invalid(std::format("channel '{}' has no invalidation bit", ch.spec.name));
    }
    const auto bit = static_cast<std::uint32_t>(ch.invalidationBit);
    auto& b = m_record[m_dataBytes + bit / 8U];
    const auto mask = static_cast<std::byte>(1U << (bit % 8U));
    b = invalid ? (b | mask) : (b & ~mask);
}

void WriterGroup::AppendRecord()
{
    m_writer->CheckWritable();
    StartRecords();
    for (auto& ch : m_channels) {
        if (!ch.vlsd) {
            continue;
        }
        const std::uint64_t offset = ch.signalData->TotalSize();
        std::vector<std::byte> entry(4 + ch.vlsdValue.size());
        StoreLe<std::uint32_t>(entry.data(), static_cast<std::uint32_t>(ch.vlsdValue.size()));
        if (!ch.vlsdValue.empty()) {
            std::memcpy(entry.data() + 4, ch.vlsdValue.data(), ch.vlsdValue.size());
        }
        ch.signalData->Append(entry);
        StoreBits(ch, offset);
    }
    if (m_writer->IsMdf3() && m_records == std::numeric_limits<std::uint32_t>::max()) {
        throw Error(errc::UnsupportedFeature, "MDF 3 channel groups are limited to 2^32 - 1 records");
    }
    if (m_columns.empty()) {
        m_data->Append(m_record);
    } else {
        AppendColumns();
    }
    ++m_records;
}

void WriterGroup::AppendRecord(std::span<const double> values)
{
    std::size_t k = 0;
    for (std::size_t i = 0; i < m_channels.size(); ++i) {
        const auto& ch = m_channels[i];
        if (ch.isVirtual || ch.valueClass > ValueClass::Float) {
            continue;
        }
        if (k >= values.size()) {
            Invalid(std::format("{} values given, but the group has more numeric channels", values.size()));
        }
        SetValue(i, values[k++]);
    }
    if (k != values.size()) {
        Invalid(std::format("{} values given, but the group has {} numeric channels", values.size(), k));
    }
    AppendRecord();
}

std::uint64_t WriterGroup::Finalize(std::uint64_t next_dg)
{
    if (m_writer->IsMdf3()) {
        return FinalizeMdf3(next_dg);
    }
    if (m_layout == DataLayout::Column) {
        StartRecords(); // a group without records still gets its column groups
        return FinalizeColumns(next_dg);
    }
    auto& w = *m_writer;
    const std::uint64_t data_link = m_data ? m_data->WriteLink() : 0;
    std::vector<std::size_t> all(m_channels.size());
    for (std::size_t i = 0; i < all.size(); ++i) {
        all[i] = i;
    }
    const std::uint64_t first_cn = WriteChannels(all, nullptr, nullptr);

    std::vector<std::byte> cg_data;
    ByteWriter c(cg_data);
    c.U64(0); // record ID
    c.U64(m_records);
    c.U16(0); // flags
    c.U16(0); // path separator
    c.Zeros(4);
    c.U32(m_dataBytes);
    c.U32((m_invalidationBits + 7U) / 8U);
    const std::uint64_t cg_links[] = {0, first_cn, w.WriteText(m_name), 0, 0, w.WriteText(m_comment)};
    const std::uint64_t cg = w.WriteBlock("CG", cg_links, cg_data);

    std::vector<std::byte> dg_data(8);
    const std::uint64_t dg_links[] = {next_dg, cg, data_link, 0};
    return w.WriteBlock("DG", dg_links, dg_data);
}

std::uint64_t WriterGroup::FinalizeColumns(std::uint64_t next_dg)
{
    auto& w = *m_writer;
    // Shared texts: all channel groups of the logical group have the same name.
    const std::uint64_t name = w.WriteText(m_name);
    const std::uint64_t comment = w.WriteText(m_comment);
    std::vector<std::uint64_t> cgs;
    std::vector<std::uint64_t> data_links;
    for (auto& column : m_columns) {
        data_links.push_back(column.dataBytes == 0 ? 0 : column.stream->WriteLink(m_timeMaster.has_value()));
        const std::uint64_t first_cn = WriteChannels(column.channels, &column.byteOffsets, &column.invalidBits);
        const bool remote = !cgs.empty();
        std::vector<std::byte> cg_data;
        ByteWriter c(cg_data);
        c.U64(0); // record ID
        c.U64(m_records);
        c.U16(remote ? 0x08U : 0x00U); // remote master
        c.U16(0);                      // path separator
        c.Zeros(4);
        c.U32(column.dataBytes);
        c.U32((column.invalBits + 7U) / 8U);
        // cg_cg_master is present only if the remote master flag is set.
        const std::uint64_t cg_links[] = {0, first_cn, name, 0, 0, comment, remote ? cgs.front() : 0};
        cgs.push_back(w.WriteBlock("CG", std::span(cg_links).first(remote ? 7U : 6U), cg_data));
    }
    // Data groups in column order (the main group first).
    for (std::size_t i = m_columns.size(); i-- > 0;) {
        std::vector<std::byte> dg_data(8);
        const std::uint64_t dg_links[] = {next_dg, cgs[i], data_links[i], 0};
        next_dg = w.WriteBlock("DG", dg_links, dg_data);
    }
    return next_dg;
}

std::uint64_t WriterGroup::WriteChannels(const std::vector<std::size_t>& channels,
                                         const std::vector<std::uint32_t>* byte_offsets,
                                         const std::vector<std::int32_t>* invalid_bits)
{
    auto& w = *m_writer;
    std::uint64_t next_cn = 0;
    for (std::size_t k = channels.size(); k-- > 0;) {
        auto& ch = m_channels[channels[k]];
        const std::uint32_t byte_offset = byte_offsets != nullptr ? (*byte_offsets)[k] : ch.byteOffset;
        const std::int32_t invalidation_bit = invalid_bits != nullptr ? (*invalid_bits)[k] : ch.invalidationBit;
        const auto& spec = ch.spec;
        const std::uint64_t sd_link = ch.vlsd ? ch.signalData->WriteLink() : 0;

        std::uint64_t cc_link = 0;
        if (spec.conversion) {
            const auto& cc = *spec.conversion;
            std::vector<std::uint64_t> links{w.WriteText(cc.name), w.WriteText(cc.unit), 0, 0};
            if (cc.type == ConversionType::Algebraic) {
                links.push_back(w.WriteText(cc.formula, false));
            } else {
                for (const auto& text : cc.texts) {
                    links.push_back(text ? w.WriteText(*text, false) : 0);
                }
            }
            std::vector<std::byte> data;
            ByteWriter d(data);
            d.U8(static_cast<std::uint8_t>(cc.type));
            d.U8(0);  // precision
            d.U16(0); // flags
            d.U16(static_cast<std::uint16_t>(links.size() - 4));
            d.U16(static_cast<std::uint16_t>(cc.values.size()));
            d.F64(0.0);
            d.F64(0.0);
            for (const double v : cc.values) {
                d.F64(v);
            }
            cc_link = w.WriteBlock("CC", links, data);
        }

        std::uint32_t flags = 0;
        if (invalidation_bit >= 0) {
            flags |= 0x02U;
        }
        if (spec.precision) {
            flags |= 0x04U;
        }
        std::vector<std::byte> data;
        ByteWriter d(data);
        d.U8(static_cast<std::uint8_t>(ch.spec.type));
        d.U8(static_cast<std::uint8_t>(spec.syncType));
        d.U8(static_cast<std::uint8_t>(spec.dataType));
        d.U8(0); // bit offset
        d.U32(byte_offset);
        d.U32(ch.storedBitCount);
        d.U32(flags);
        d.U32(invalidation_bit >= 0 ? static_cast<std::uint32_t>(invalidation_bit) : 0U);
        d.U8(spec.precision.value_or(0xFF));
        d.U8(0);  // alignment
        d.U16(0); // attachment count
        d.Zeros(6 * 8);
        const std::uint64_t links[] = {next_cn, 0,       w.WriteText(spec.name, false), 0,
                                       cc_link, sd_link, w.WriteText(spec.unit),        w.WriteText(spec.comment)};
        next_cn = w.WriteBlock("CN", links, data);
    }
    return next_cn;
}

// --- WriterImpl ---------------------------------------------------------------

namespace {

/// Validates the options (before the file is created) and selects the version.
Version CheckOptions(const WriterOptions& options)
{
    if (options.blockSize == 0) {
        Invalid("block size must not be 0");
    }
    std::uint16_t required = RequiredVersion(options.compression.algorithm);
    if (options.layout == DataLayout::Column) {
        required = std::max<std::uint16_t>(required, 420);
    }
    if (!options.version) {
        return Version{std::max<std::uint16_t>(410, required)};
    }
    const std::uint16_t v = options.version->number;
    const auto supported = [](std::initializer_list<std::uint16_t> versions, std::uint16_t number) {
        return std::find(versions.begin(), versions.end(), number) != versions.end();
    };
    if (v >= 300 && v < 400) {
        if (!supported({300, 301, 310, 320, 330}, v)) {
            Invalid(std::format("cannot write MDF version {}; MDF 3 output is version 3.00, 3.01, 3.10, 3.20 or 3.30", v));
        }
        if (options.compression.algorithm != CompressionAlgorithm::None) {
            Invalid("MDF 3 does not support compression");
        }
        if (options.layout == DataLayout::Column) {
            Invalid("MDF 3 does not support column-oriented storage");
        }
        return *options.version;
    }
    if (!supported({400, 410, 411, 420, 430}, v)) {
        Invalid(std::format("cannot write MDF version {}; MDF 4 output is version 4.00, 4.10, 4.11, 4.20 or 4.30", v));
    }
    if (v < required) {
        Invalid(std::format("the selected compression or layout requires MDF version {} or later", required));
    }
    return *options.version;
}

} // namespace

WriterImpl::WriterImpl(const std::filesystem::path& path, const WriterOptions& options)
    : m_options(options), m_version(CheckOptions(options)), m_diagnostics(options.logger), m_sink(path),
      m_startTimeNs(NowNs())
{
    if (IsMdf3()) {
        WriteIdBlock3(false);
        (void)WriteBlock3("HD", HeaderData3(0, 0, 0));
        return;
    }
    WriteIdBlock(false);
    const std::uint64_t links[hd_link_count] = {};
    (void)WriteBlock("HD", links, HeaderData(0, 0, 0));
}

void WriterImpl::WriteIdBlock(bool finalized)
{
    std::vector<std::byte> id;
    ByteWriter w(id);
    w.FixedString(finalized ? "MDF     " : "UnFinMF ", 8);
    const std::string version =
        std::format("{}.{:02}", m_version.MajorNumber(), m_version.MinorNumber()) + std::string(4, ' ');
    w.FixedString(version, 8);
    w.FixedString(m_options.programId, 8);
    w.Zeros(4);
    w.U16(m_version.number);
    w.Zeros(30);
    w.U16(0);                        // id_unfin_flags
    w.U16(finalized ? 0U : 0x0001U); // custom: metadata not written yet (mdflib)
    if (finalized) {
        m_sink.Patch(0, id);
    } else {
        m_sink.Write(id);
    }
}

std::vector<std::byte> WriterImpl::HeaderData(std::uint64_t, std::uint64_t, std::uint64_t) const
{
    std::vector<std::byte> data;
    ByteWriter w(data);
    w.U64(static_cast<std::uint64_t>(m_startTimeNs));
    w.I16(m_timezone ? m_timezone->first : std::int16_t{0});
    w.I16(m_timezone ? m_timezone->second : std::int16_t{0});
    w.U8(static_cast<std::uint8_t>((m_localTime ? 0x01U : 0U) | (m_timezone ? 0x02U : 0U)));
    w.U8(0); // time class
    w.U8(0); // flags
    w.U8(0);
    w.F64(0.0);
    w.F64(0.0);
    return data;
}

void WriterImpl::CheckWritable() const
{
    if (m_finalized) {
        Invalid("the writer has been finalized");
    }
    if (m_failed) {
        throw Error(errc::IoError, "the writer failed earlier and cannot continue");
    }
}

void WriterImpl::CheckCancelled() const
{
    ThrowIfCancelled(m_options.stop);
}

std::uint64_t WriterImpl::WriteBlock(std::string_view type, std::span<const std::uint64_t> links,
                                     std::span<const std::byte> data)
{
    try {
        m_sink.Align8();
        const std::uint64_t offset = m_sink.Position();
        std::vector<std::byte> header;
        header.reserve(block_header_size + 8U * links.size());
        ByteWriter w(header);
        w.FixedString("##", 2);
        w.FixedString(type, 2);
        w.Zeros(4);
        w.U64(block_header_size + 8U * links.size() + data.size());
        w.U64(links.size());
        for (const auto link : links) {
            w.U64(link);
        }
        m_sink.Write(header);
        m_sink.Write(data);
        return offset;
    } catch (...) {
        m_failed = true;
        throw;
    }
}

std::uint8_t WriterImpl::ListZipType(bool transposed) const noexcept
{
    return static_cast<std::uint8_t>(
        ToZipType(m_options.compression.algorithm, transposed && m_options.compression.transpose));
}

WrittenBlock WriterImpl::WriteDataBlock(const char* type, std::span<const std::byte> data,
                                        std::size_t transpose_columns)
{
    try {
        CheckCancelled();
    } catch (...) {
        m_failed = true;
        throw;
    }
    const auto& compression = m_options.compression;
    if (compression.algorithm != CompressionAlgorithm::None) {
        const bool transposed = compression.transpose && transpose_columns > 1;
        const ZipType zip = ToZipType(compression.algorithm, transposed);
        const auto parameter = static_cast<std::uint32_t>(transposed ? transpose_columns : 0);
        auto compressed = Compress(zip, data, parameter, compression.level);
        if (compressed.size() + dz_header_size < data.size()) {
            std::vector<std::byte> dz;
            dz.reserve(dz_header_size + compressed.size());
            ByteWriter w(dz);
            w.FixedString(type, 2);
            w.U8(static_cast<std::uint8_t>(zip));
            w.U8(0);
            w.U32(parameter);
            w.U64(data.size());
            w.U64(compressed.size());
            w.Bytes(compressed);
            return {WriteBlock("DZ", {}, dz), data.size(), true};
        }
        // Compression does not pay off: store the original block (as recommended).
    }
    return {WriteBlock(type, {}, data), data.size(), false};
}

std::uint64_t WriterImpl::WriteText(std::string_view text, bool optional)
{
    if (optional && text.empty()) {
        return 0;
    }
    std::vector<std::byte> data;
    ByteWriter w(data);
    w.FixedString(text, text.size());
    w.U8(0);
    w.Align(8);
    return WriteBlock("TX", {}, data);
}

std::uint64_t WriterImpl::WriteXml(std::string_view xml)
{
    std::vector<std::byte> data;
    ByteWriter w(data);
    w.FixedString(xml, xml.size());
    w.U8(0);
    w.Align(8);
    return WriteBlock("MD", {}, data);
}

ChannelGroupWriter WriterImpl::AddChannelGroup(std::string_view name, std::string_view comment, DataLayout layout)
{
    CheckWritable();
    if (layout == DataLayout::Column && m_version.number < 420) {
        Invalid(std::format("column-oriented storage requires MDF version 4.20 or later (writing {}.{:02})",
                            m_version.MajorNumber(), m_version.MinorNumber()));
    }
    m_groups.push_back(std::make_unique<WriterGroup>(*this, std::string(name), std::string(comment), layout));
    return ChannelGroupWriter(m_groups.back().get());
}

void WriterImpl::SetStartTime(std::int64_t ns, bool local) noexcept
{
    m_startTimeNs = ns;
    m_localTime = local;
}

void WriterImpl::SetTimezone(std::int16_t tz_min, std::int16_t dst_min) noexcept
{
    m_timezone = std::make_pair(tz_min, dst_min);
}

void WriterImpl::SetProperty(std::string_view name, std::string_view value)
{
    for (auto& [key, v] : m_properties) {
        if (key == name) {
            v = value;
            return;
        }
    }
    m_properties.emplace_back(name, value);
}

void WriterImpl::Finalize()
{
    if (m_finalized) {
        return;
    }
    CheckWritable();
    if (IsMdf3()) {
        FinalizeMdf3();
        return;
    }
    try {
        CheckCancelled();

        std::uint64_t dg_first = 0;
        for (auto it = m_groups.rbegin(); it != m_groups.rend(); ++it) {
            CheckCancelled();
            dg_first = (*it)->Finalize(dg_first);
        }

        const std::string fh_xml =
            std::format("<FHcomment><TX>created</TX><tool_id>mdflib</tool_id><tool_vendor>mdflib</tool_vendor>"
                        "<tool_version>{}</tool_version></FHcomment>",
                        EscapeXml(LibraryVersion()));
        std::vector<std::byte> fh_data;
        ByteWriter f(fh_data);
        f.U64(static_cast<std::uint64_t>(NowNs()));
        f.I16(0);
        f.I16(0);
        f.U8(0);
        f.Zeros(3);
        const std::uint64_t fh_links[] = {0, WriteXml(fh_xml)};
        const std::uint64_t fh = WriteBlock("FH", fh_links, fh_data);

        std::uint64_t hd_comment = 0;
        if (!m_comment.empty() || !m_properties.empty()) {
            std::string xml = "<HDcomment><TX>" + EscapeXml(m_comment) + "</TX>";
            if (!m_properties.empty()) {
                xml += "<common_properties>";
                for (const auto& [key, value] : m_properties) {
                    xml += std::format("<e name=\"{}\">{}</e>", EscapeXml(key), EscapeXml(value));
                }
                xml += "</common_properties>";
            }
            xml += "</HDcomment>";
            hd_comment = WriteXml(xml);
        }

        // Patch the HD block (links and data) written at offset 64.
        std::vector<std::byte> hd;
        ByteWriter h(hd);
        for (const auto link : {dg_first, fh, std::uint64_t{0}, std::uint64_t{0}, std::uint64_t{0}, hd_comment}) {
            h.U64(link);
        }
        h.Bytes(HeaderData(dg_first, fh, hd_comment));
        m_sink.Patch(hd_offset + block_header_size, hd);

        WriteIdBlock(true);
        m_sink.Close();
        m_finalized = true;
    } catch (...) {
        m_failed = true;
        throw;
    }
}

} // namespace mdf::detail
