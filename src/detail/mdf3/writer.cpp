//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// MDF 3.30 output of the writer (decision D21). The record building is shared
// with MDF 4 (detail/mdf4/writer.cpp); this file holds the MDF 3 specifics:
// channel restrictions, contiguous data blocks and the metadata blocks.

#include "detail/mdf4/writer.hpp"

#include <mdf/error.hpp>

#include "detail/conv/formula.hpp"
#include "detail/util/byte_writer.hpp"

#include <chrono>
#include <cmath>
#include <format>
#include <limits>

namespace mdf::detail {

namespace {

constexpr std::uint64_t hd_offset = 64;
constexpr std::size_t block_header_size = 4;
constexpr std::size_t max_block_size = 65535;
constexpr std::size_t cc_fixed_size = 46;
// LINKs are unsigned since MDF 3.20 (4 GiB), signed before (2 GiB).
constexpr std::uint64_t max_file_size = std::numeric_limits<std::uint32_t>::max();
constexpr std::uint64_t max_file_size_signed = std::numeric_limits<std::int32_t>::max();
constexpr std::uint32_t max_start_offset_bytes = 8191; // start offset in bits is a UINT16

[[noreturn]] void Invalid(std::string_view message)
{
    throw Error(errc::InvalidArgument, std::string(message));
}

std::vector<std::byte> Encode(std::string_view utf8)
{
    return EncodeText(utf8, TextEncoding::Windows1252);
}

/// CHAR[width] field: Windows-1252, truncated to width - 1 bytes, NUL-padded.
void FixedText(ByteWriter& w, std::string_view utf8, std::size_t width)
{
    const auto bytes = Encode(utf8);
    const std::size_t n = std::min(bytes.size(), width - 1U);
    w.Bytes(std::span(bytes.data(), n));
    w.Zeros(width - n);
}

std::size_t ConversionParameterBytes(const ConversionSpec& cc)
{
    switch (cc.type) {
    case ConversionType::TableInterpolated:
    case ConversionType::Table:
        return 8U * cc.values.size();
    case ConversionType::ValueToText:
        return 40U * cc.values.size();
    case ConversionType::RangeToText:
        return 20U * (cc.values.size() / 2U + 1U);
    case ConversionType::Algebraic:
        return 256;
    default:
        return 8U * cc.values.size();
    }
}

void ValidateMdf3Conversion(const ConversionSpec& cc, std::string_view channel)
{
    const auto fail = [&](std::string_view what) {
        Invalid(std::format("channel '{}': {} conversion: {}", channel, ToString(cc.type), what));
    };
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
    case ConversionType::Polynomial:
        ok = nv == 6 && nt == 0;
        break;
    case ConversionType::Exponential:
    case ConversionType::Logarithmic:
        ok = nv == 7 && nt == 0;
        break;
    case ConversionType::Algebraic:
        if (cc.formula.empty()) {
            fail("a formula is required");
        }
        if (Encode(cc.formula).size() > 255U) {
            fail("MDF 3 formulas are limited to 255 characters");
        }
        try {
            (void)Formula::Parse(cc.formula);
        } catch (const Error& e) {
            fail(e.what());
        }
        break;
    case ConversionType::TableInterpolated:
    case ConversionType::Table:
        ok = nv >= 2 && nv % 2 == 0 && nt == 0;
        break;
    case ConversionType::ValueToText:
        ok = nt == nv + 1;
        if (ok && cc.texts.back()) {
            fail("MDF 3 text tables have no default text");
        }
        for (std::size_t i = 0; ok && i < nv; ++i) {
            if (!cc.texts[i]) {
                fail("MDF 3 text tables cannot hold NIL entries");
            }
        }
        break;
    case ConversionType::RangeToText:
        ok = nv % 2 == 0 && nt == nv / 2 + 1;
        break;
    default:
        fail("not available in MDF 3");
    }
    if (!ok) {
        fail(std::format("invalid number of values ({}) or texts ({})", nv, nt));
    }
    if (cc_fixed_size + ConversionParameterBytes(cc) > max_block_size) {
        fail("too many entries for an MDF 3 conversion block");
    }
}

/// MDF 3 signal data type for a channel.
std::uint16_t DataTypeCode(const WriterChannel& ch)
{
    const auto& spec = ch.spec;
    switch (spec.dataType) {
    case DataType::UnsignedLe:
        return 0; // default byte order of the file: little endian
    case DataType::SignedLe:
        return 1;
    case DataType::FloatLe:
        return ch.storedBitCount == 32 ? 2 : 3;
    case DataType::UnsignedBe:
        return 9;
    case DataType::SignedBe:
        return 10;
    case DataType::FloatBe:
        return ch.storedBitCount == 32 ? 11 : 12;
    case DataType::StringLatin1:
        return 7;
    default:
        return 8; // byte array, CANopen date/time
    }
}

struct CivilTime
{
    std::string date; ///< "DD:MM:YYYY"
    std::string time; ///< "HH:MM:SS"
};

CivilTime FormatCivil(std::int64_t ns)
{
    using namespace std::chrono;
    const sys_time<nanoseconds> tp{nanoseconds(ns)};
    const auto day = floor<days>(tp);
    const year_month_day ymd{day};
    const hh_mm_ss hms{floor<seconds>(tp - day)};
    return {std::format("{:02}:{:02}:{:04}", static_cast<unsigned>(ymd.day()), static_cast<unsigned>(ymd.month()),
                        static_cast<int>(ymd.year())),
            std::format("{:02}:{:02}:{:02}", hms.hours().count(), hms.minutes().count(), hms.seconds().count())};
}

} // namespace

void ValidateMdf3Channel(const ChannelSpec& spec, std::uint16_t version)
{
    const auto fail = [&](std::string_view what) { Invalid(std::format("channel '{}': {}", spec.name, what)); };
    if (version < 310 &&
        (spec.dataType == DataType::UnsignedBe || spec.dataType == DataType::SignedBe ||
         spec.dataType == DataType::FloatBe)) {
        fail(std::format("big-endian values require MDF 3.10 or later (writing {}.{:02})", version / 100,
                         version % 100));
    }

    switch (spec.type) {
    case ChannelType::FixedLength:
        break;
    case ChannelType::Master:
    case ChannelType::VirtualMaster:
        if (spec.syncType != SyncType::Time) {
            fail("MDF 3 master channels are time channels");
        }
        break;
    default:
        fail(std::format("channel type {} is not available in MDF 3", ToString(spec.type)));
    }
    if (spec.hasInvalidationBit) {
        fail("MDF 3 has no invalidation bits");
    }
    switch (spec.dataType) {
    case DataType::FloatLe:
    case DataType::FloatBe:
        if (spec.bitCount == 16) {
            fail("MDF 3 has no 16-bit floating-point values");
        }
        break;
    case DataType::StringLatin1:
    case DataType::StringUtf8:
    case DataType::StringUtf16Le:
    case DataType::StringUtf16Be:
    case DataType::StringBom:
    case DataType::ByteArray:
        if (spec.bitCount == 0) {
            fail("MDF 3 has no variable length signal data");
        }
        break;
    case DataType::CanOpenDate:
    case DataType::CanOpenTime: {
        const std::uint32_t bits = spec.dataType == DataType::CanOpenDate ? 56 : 48;
        if (spec.bitCount != bits) {
            fail(std::format("{} values have {} bits", ToString(spec.dataType), bits));
        }
        if (spec.conversion) {
            fail("CANopen date/time channels take no conversion in MDF 3");
        }
        break;
    }
    case DataType::UnsignedLe:
    case DataType::UnsignedBe:
    case DataType::SignedLe:
    case DataType::SignedBe:
        break;
    default:
        fail(std::format("data type {} is not available in MDF 3", ToString(spec.dataType)));
    }
    if (spec.conversion) {
        ValidateMdf3Conversion(*spec.conversion, spec.name);
    }
}

// --- BlockStream ------------------------------------------------------------------

void BlockStream::FlushMdf3()
{
    try {
        m_writer->CheckCancelled();
        if (!m_spool && m_writer->ClaimDirect(this)) {
            if (m_directOffset == 0) {
                m_directOffset = m_writer->Sink().Position();
            }
            m_writer->WriteRaw3(m_buffer);
        } else {
            if (!m_spool) {
                m_spool = m_writer->CreateSpool();
            }
            m_spool->Write(m_buffer);
        }
    } catch (...) {
        m_writer->MarkFailed();
        throw;
    }
    m_buffer.clear();
}

std::uint64_t BlockStream::WriteLinkMdf3()
{
    if (m_total == 0) {
        return 0;
    }
    if (m_writer->IsDirect(this)) {
        Flush();
        return m_directOffset;
    }
    auto& sink = m_writer->Sink();
    const std::uint64_t offset = sink.Position();
    if (m_spool) {
        Flush();
        m_writer->CheckFileSize3(offset + m_spool->Size());
        try {
            m_spool->CopyTo(sink);
        } catch (...) {
            m_writer->MarkFailed();
            throw;
        }
        m_spool.reset();
    } else {
        m_writer->WriteRaw3(m_buffer);
        m_buffer.clear();
    }
    return offset;
}

// --- WriterGroup --------------------------------------------------------------

void WriterGroup::FlushDirect()
{
    if (m_data && m_writer->IsDirect(m_data.get())) {
        m_data->Flush();
    }
}

std::uint64_t WriterGroup::FinalizeMdf3(std::uint64_t next_dg)
{
    auto& w = *m_writer;
    const std::uint64_t data_link = m_data ? m_data->WriteLink() : 0;

    std::uint32_t next_cn = 0;
    for (auto it = m_channels.rbegin(); it != m_channels.rend(); ++it) {
        const auto& ch = *it;
        const auto& spec = ch.spec;
        const bool master = spec.type == ChannelType::Master || spec.type == ChannelType::VirtualMaster;

        // A virtual time channel stores time = index * sampling rate; a
        // linear conversion's factor becomes the sampling rate.
        std::optional<ConversionSpec> conversion = spec.conversion;
        double sampling_rate = 0.0;
        if (ch.isVirtual) {
            sampling_rate = 1.0;
            if (conversion && conversion->type == ConversionType::Linear) {
                sampling_rate = conversion->values[1];
                if (conversion->values[0] == 0.0) {
                    conversion->type = ConversionType::Identity;
                    conversion->values.clear();
                } else {
                    conversion->values[1] = 1.0;
                }
            }
        }

        // CC block: the conversion, or the unit (MDF 3 units live in the CC).
        std::uint32_t cc_link = 0;
        const std::string& unit = !spec.unit.empty() || !conversion ? spec.unit : conversion->unit;
        const bool date_time = spec.dataType == DataType::CanOpenDate || spec.dataType == DataType::CanOpenTime;
        if (conversion || !unit.empty() || date_time) {
            std::vector<std::uint32_t> text_links;
            if (conversion && conversion->type == ConversionType::RangeToText) {
                const auto& texts = conversion->texts;
                text_links.push_back(texts.back() ? w.WriteText3(*texts.back()) : 0); // default first
                for (std::size_t i = 0; i + 1 < texts.size(); ++i) {
                    text_links.push_back(texts[i] ? w.WriteText3(*texts[i]) : 0);
                }
            }

            std::vector<std::byte> data;
            ByteWriter d(data);
            d.U16(0); // physical range not valid
            d.F64(0.0);
            d.F64(0.0);
            FixedText(d, unit, 20);
            const auto type = conversion ? conversion->type : ConversionType::Identity;
            const auto& v = conversion ? conversion->values : std::vector<double>{};
            const auto header = [&](std::uint16_t code, std::size_t count) {
                d.U16(code);
                d.U16(static_cast<std::uint16_t>(count));
            };
            switch (type) {
            case ConversionType::Linear:
                header(0, 2);
                break;
            case ConversionType::Polynomial:
                header(6, 6);
                break;
            case ConversionType::Exponential:
                header(7, 7);
                break;
            case ConversionType::Logarithmic:
                header(8, 7);
                break;
            case ConversionType::Rational:
                header(9, 6);
                break;
            case ConversionType::TableInterpolated:
                header(1, v.size() / 2U);
                break;
            case ConversionType::Table:
                header(2, v.size() / 2U);
                break;
            case ConversionType::Algebraic:
                header(10, Encode(conversion->formula).size());
                FixedText(d, conversion->formula, 256);
                break;
            case ConversionType::ValueToText:
                header(11, v.size());
                for (std::size_t i = 0; i < v.size(); ++i) {
                    d.F64(v[i]);
                    FixedText(d, *conversion->texts[i], 32);
                }
                break;
            case ConversionType::RangeToText:
                header(12, text_links.size());
                d.F64(0.0);
                d.F64(0.0);
                d.U32(text_links[0]);
                for (std::size_t i = 0; i + 1 < text_links.size(); ++i) {
                    d.F64(v[2U * i]);
                    d.F64(v[2U * i + 1U]);
                    d.U32(text_links[i + 1U]);
                }
                break;
            default: // identity, CANopen date/time
                header(spec.dataType == DataType::CanOpenDate   ? 132
                       : spec.dataType == DataType::CanOpenTime ? 133
                                                                : 65535,
                       0);
                break;
            }
            if (type != ConversionType::Algebraic && type != ConversionType::ValueToText &&
                type != ConversionType::RangeToText) {
                for (const double x : v) {
                    d.F64(x);
                }
            }
            cc_link = w.WriteBlock3("CC", data);
        }

        const std::uint32_t long_name = Encode(spec.name).size() > 31U ? w.WriteText3(spec.name) : 0;
        const std::uint32_t comment = w.WriteText3(spec.comment);
        const bool use_extra_offset = ch.byteOffset > max_start_offset_bytes;

        std::vector<std::byte> data;
        ByteWriter d(data);
        d.U32(next_cn);
        d.U32(cc_link);
        d.U32(0); // CE
        d.U32(0); // CD
        d.U32(comment);
        d.U16(master ? 1 : 0);
        FixedText(d, spec.name, 32);
        FixedText(d, spec.comment, 128);
        d.U16(static_cast<std::uint16_t>(use_extra_offset ? 0U : ch.byteOffset * 8U));
        d.U16(static_cast<std::uint16_t>(ch.isVirtual ? 0U : ch.storedBitCount));
        d.U16(ch.isVirtual ? 0 : DataTypeCode(ch));
        d.U16(0); // value range not valid
        d.F64(0.0);
        d.F64(0.0);
        d.F64(sampling_rate);
        d.U32(long_name);
        d.U32(0); // display name
        d.U16(static_cast<std::uint16_t>(use_extra_offset ? ch.byteOffset : 0U));
        next_cn = w.WriteBlock3("CN", data);
    }

    std::vector<std::byte> cg_data;
    ByteWriter c(cg_data);
    c.U32(0); // next CG
    c.U32(next_cn);
    c.U32(w.WriteText3(m_comment.empty() ? m_name : m_comment));
    c.U16(0); // record ID
    c.U16(static_cast<std::uint16_t>(m_channels.size()));
    c.U16(static_cast<std::uint16_t>(m_dataBytes));
    c.U32(static_cast<std::uint32_t>(m_records));
    if (w.FileVersion().number >= 330) {
        c.U32(0); // SR (since 3.30)
    }
    const std::uint32_t cg = w.WriteBlock3("CG", cg_data);

    std::vector<std::byte> dg_data;
    ByteWriter g(dg_data);
    g.U32(static_cast<std::uint32_t>(next_dg));
    g.U32(cg);
    g.U32(0); // TR
    g.U32(static_cast<std::uint32_t>(data_link));
    g.U16(1); // channel groups
    g.U16(0); // record IDs
    g.U32(0); // reserved
    return w.WriteBlock3("DG", dg_data);
}

// --- WriterImpl ---------------------------------------------------------------

void WriterImpl::CheckFileSize3(std::uint64_t end)
{
    const bool signed_links = m_version.number < 320;
    if (end > (signed_links ? max_file_size_signed : max_file_size)) {
        m_failed = true;
        throw Error(errc::UnsupportedFeature,
                    signed_links ? "MDF 3 files before version 3.20 are limited to 2 GiB" : "MDF 3 files are limited to 4 GiB");
    }
}

void WriterImpl::WriteRaw3(std::span<const std::byte> data)
{
    CheckFileSize3(m_sink.Position() + data.size());
    try {
        m_sink.Write(data);
    } catch (...) {
        m_failed = true;
        throw;
    }
}

bool WriterImpl::ClaimDirect(const BlockStream* stream) noexcept
{
    if (m_direct == nullptr) {
        m_direct = stream;
    }
    return m_direct == stream;
}

std::unique_ptr<SpoolFile> WriterImpl::CreateSpool()
{
    auto path = m_sink.Path();
    path += std::format(".~mdflib{}.tmp", ++m_spoolCount);
    return std::make_unique<SpoolFile>(std::move(path));
}

std::uint32_t WriterImpl::WriteBlock3(std::string_view type, std::span<const std::byte> data)
{
    const std::size_t size = block_header_size + data.size();
    if (size > max_block_size) {
        Invalid(std::format("MDF 3 {} block of {} bytes exceeds the 64 KiB block limit", type, size));
    }
    const std::uint64_t offset = m_sink.Position();
    CheckFileSize3(offset + size);
    try {
        std::vector<std::byte> header;
        ByteWriter w(header);
        w.FixedString(type, 2);
        w.U16(static_cast<std::uint16_t>(size));
        m_sink.Write(header);
        m_sink.Write(data);
    } catch (...) {
        m_failed = true;
        throw;
    }
    return static_cast<std::uint32_t>(offset);
}

std::uint32_t WriterImpl::WriteText3(std::string_view text)
{
    if (text.empty()) {
        return 0;
    }
    auto bytes = Encode(text);
    bytes.resize(std::min(bytes.size(), max_block_size - block_header_size - 1U));
    bytes.push_back(std::byte{0});
    return WriteBlock3("TX", bytes);
}

void WriterImpl::WriteIdBlock3(bool finalized)
{
    std::vector<std::byte> id;
    ByteWriter w(id);
    w.FixedString(finalized ? "MDF     " : "UnFinMF ", 8);
    w.FixedString(std::format("{}.{:02}", m_version.MajorNumber(), m_version.MinorNumber()), 8);
    w.FixedString(m_options.programId, 8);
    w.U16(0);    // default byte order: little endian
    w.U16(0);    // IEEE 754 floating-point format
    w.U16(m_version.number);
    w.U16(m_version.number >= 330 ? 1252U : 0U); // code page of the texts (since 3.30)
    w.Zeros(28);
    w.U16(0);
    w.U16(finalized ? 0U : 0x0001U); // custom: metadata not written yet (mdflib)
    if (finalized) {
        m_sink.Patch(0, id);
    } else {
        m_sink.Write(id);
    }
}

std::vector<std::byte> WriterImpl::HeaderData3(std::uint32_t dg_first, std::uint32_t comment,
                                               std::size_t dg_count) const
{
    // Date/time strings show local time (with DST); the time stamp is local
    // time without DST, i.e. UTC + UTC offset (whole hours in MDF 3).
    std::int64_t display = m_startTimeNs;
    std::int64_t stamp = m_startTimeNs;
    std::int16_t offset_h = 0;
    if (!m_localTime && m_timezone) {
        offset_h = static_cast<std::int16_t>(m_timezone->first / 60);
        constexpr std::int64_t ns_per_min = 60'000'000'000;
        display += (std::int64_t{m_timezone->first} + m_timezone->second) * ns_per_min;
        stamp += std::int64_t{offset_h} * 60 * ns_per_min;
    }
    const auto civil = FormatCivil(display);
    const auto property = [&](std::string_view name) -> std::string_view {
        for (const auto& [key, value] : m_properties) {
            if (key == name) {
                return value;
            }
        }
        return {};
    };

    std::vector<std::byte> data;
    ByteWriter w(data);
    w.U32(dg_first);
    w.U32(comment);
    w.U32(0); // PR
    w.U16(static_cast<std::uint16_t>(dg_count));
    w.FixedString(civil.date, 10);
    w.FixedString(civil.time, 8);
    for (const char* key : {"author", "department", "project", "subject"}) {
        FixedText(w, property(key), 32);
    }
    if (m_version.number < 320) {
        return data; // time stamp and time quality since 3.20
    }
    w.U64(stamp > 0 ? static_cast<std::uint64_t>(stamp) : 0U);
    w.I16(offset_h);
    w.U16(0); // time quality: local PC reference time
    FixedText(w, "Local PC Reference Time", 32);
    return data;
}

void WriterImpl::FinalizeMdf3()
{
    try {
        CheckCancelled();
        // The group writing directly into the file must complete its data
        // before any other block is written.
        for (auto& group : m_groups) {
            group->FlushDirect();
        }
        std::uint64_t dg_first = 0;
        for (auto it = m_groups.rbegin(); it != m_groups.rend(); ++it) {
            CheckCancelled();
            dg_first = (*it)->Finalize(dg_first);
        }
        for (const auto& [key, value] : m_properties) {
            if (key != "author" && key != "department" && key != "project" && key != "subject") {
                m_diagnostics.Info({"HD", hd_offset}, "property '{}' cannot be stored in MDF 3; dropped", key);
            }
        }
        const std::uint32_t comment = WriteText3(m_comment);
        m_sink.Patch(hd_offset + block_header_size,
                     HeaderData3(static_cast<std::uint32_t>(dg_first), comment, m_groups.size()));
        WriteIdBlock3(true);
        m_sink.Close();
        m_finalized = true;
    } catch (...) {
        m_failed = true;
        throw;
    }
}

} // namespace mdf::detail
