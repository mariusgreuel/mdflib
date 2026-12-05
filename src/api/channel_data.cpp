//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// Data access of mdf::Channel.

#include <mdf/channel.hpp>
#include <mdf/error.hpp>

#include "detail/data/channel_reader.hpp"
#include "detail/file_impl.hpp"

#include <format>
#include <limits>

namespace mdf {

namespace {

using detail::ChannelReader;
using detail::ValueClass;

[[noreturn]] void NotAvailable(const detail::model::Channel& ch, std::string_view what)
{
    throw Error(errc::InvalidArgument,
                std::format("channel '{}' (data type {}): {}", ch.name, ToString(ch.dataType), what));
}

std::string FormatNumber(double v)
{
    return std::format("{}", v);
}

/// Visits every record of the (clipped) range, at most `limit` samples.
template <typename Visit>
std::size_t ForEachRecord(const ChannelReader& reader, SampleRange range, std::uint64_t limit,
                          const std::stop_token& stop, Visit&& visit)
{
    const auto& group = reader.Group();
    const std::uint64_t count = std::min(group.ClipCount(range.first, range.count), limit);
    const std::size_t record_size = group.RecordSize();
    std::size_t done = 0;
    group.ForEachChunk(range.first, count, detail::RecordsPerChunk(record_size), stop,
                       [&](std::uint64_t first, std::span<const std::byte> records, std::size_t n) {
                           const std::byte* base = records.data();
                           for (std::size_t i = 0; i < n; ++i) {
                               visit(base + i * record_size, first + i, done++);
                           }
                       });
    return done;
}

double PhysicalOf(const ChannelReader& reader, const std::byte* record, std::uint64_t index,
                  detail::ViewBuffer& scratch)
{
    const auto& decoder = reader.Decoder();
    if (decoder.IsNumeric()) {
        return reader.Conversion().ToDouble(decoder.Raw(record, index));
    }
    const auto value = reader.Conversion().Convert(reader.Text(record, index, scratch));
    if (const auto* d = std::get_if<double>(&value)) {
        return *d;
    }
    return std::numeric_limits<double>::quiet_NaN();
}

void RequirePhysicalNumbers(const ChannelReader& reader)
{
    const auto& decoder = reader.Decoder();
    if (decoder.IsNumeric()) {
        return;
    }
    const auto& model = reader.Model();
    if (decoder.Class() == ValueClass::Text && !reader.Conversion().IsIdentity()) {
        return; // text to value conversion
    }
    NotAvailable(model, "no numeric physical values (use ReadText or ReadBytes)");
}

template <typename T>
std::size_t ReadRawIntegers(const ChannelReader& reader, SampleRange range, std::span<T> out,
                            const std::stop_token& stop)
{
    const auto& decoder = reader.Decoder();
    const auto cls = decoder.Class();
    if ((cls != ValueClass::Unsigned && cls != ValueClass::Signed && cls != ValueClass::Index) ||
        (cls == ValueClass::Index && decoder.IndexScale() != 1.0)) {
        NotAvailable(reader.Model(), "exact integer raw values require an integer or virtual channel");
    }
    return ForEachRecord(reader, range, out.size(), stop,
                         [&](const std::byte* record, std::uint64_t index, std::size_t i) {
                             switch (cls) {
                             case ValueClass::Unsigned:
                                 out[i] = static_cast<T>(decoder.RawUnsigned(record));
                                 break;
                             case ValueClass::Signed:
                                 out[i] = static_cast<T>(decoder.RawSigned(record));
                                 break;
                             default:
                                 out[i] = static_cast<T>(index);
                                 break;
                             }
                         });
}

/// Raw (or physical) values of a numeric channel, decoded and converted a
/// chunk at a time.
std::size_t ReadNumbers(const ChannelReader& reader, SampleRange range, std::span<double> out, bool physical,
                        const std::stop_token& stop)
{
    const auto& group = reader.Group();
    const std::uint64_t count = std::min<std::uint64_t>(group.ClipCount(range.first, range.count), out.size());
    const std::size_t record_size = group.RecordSize();
    std::size_t done = 0;
    group.ForEachChunk(range.first, count, detail::RecordsPerChunk(record_size), stop,
                       [&](std::uint64_t first, std::span<const std::byte> records, std::size_t n) {
                           double* dst = out.data() + done;
                           reader.Decoder().RawBulk(records.data(), n, record_size, first, dst);
                           if (physical) {
                               reader.Conversion().ToDoubleBulk(dst, dst, n);
                           }
                           done += n;
                       });
    return done;
}

} // namespace

std::uint64_t Channel::AvailableSampleCount(std::stop_token stop) const
{
    const detail::Diagnostics diagnostics(m_file->logger);
    const auto layout = detail::ResolveElement(m_file->model, *m_dg, *m_cg, *m_ch, m_element);
    return detail::GroupReader(*m_file, *m_dg, *m_cg, diagnostics, stop, layout.selector).SampleCount();
}

std::size_t Channel::ReadRawInto(SampleRange range, std::span<double> out, std::stop_token stop) const
{
    const ChannelReader reader(*m_file, *m_dg, *m_cg, *m_ch, stop, m_element);
    if (!reader.Decoder().IsNumeric()) {
        NotAvailable(*m_ch, "no numeric raw values (use ReadText or ReadBytes)");
    }
    return ReadNumbers(reader, range, out, false, stop);
}

std::size_t Channel::ReadRawInto(SampleRange range, std::span<std::int64_t> out, std::stop_token stop) const
{
    return ReadRawIntegers(ChannelReader(*m_file, *m_dg, *m_cg, *m_ch, stop, m_element), range, out, stop);
}

std::size_t Channel::ReadRawInto(SampleRange range, std::span<std::uint64_t> out, std::stop_token stop) const
{
    return ReadRawIntegers(ChannelReader(*m_file, *m_dg, *m_cg, *m_ch, stop, m_element), range, out, stop);
}

std::size_t Channel::ReadPhysicalInto(SampleRange range, std::span<double> out, std::stop_token stop) const
{
    const ChannelReader reader(*m_file, *m_dg, *m_cg, *m_ch, stop, m_element);
    RequirePhysicalNumbers(reader);
    if (reader.Decoder().IsNumeric()) {
        return ReadNumbers(reader, range, out, true, stop);
    }
    detail::ViewBuffer scratch;
    return ForEachRecord(reader, range, out.size(), stop,
                         [&](const std::byte* record, std::uint64_t index, std::size_t i) {
                             out[i] = PhysicalOf(reader, record, index, scratch);
                         });
}

std::vector<double> Channel::ReadRaw(SampleRange range, std::stop_token stop) const
{
    const ChannelReader reader(*m_file, *m_dg, *m_cg, *m_ch, stop, m_element);
    if (!reader.Decoder().IsNumeric()) {
        NotAvailable(*m_ch, "no numeric raw values (use ReadText or ReadBytes)");
    }
    std::vector<double> values(reader.Group().ClipCount(range.first, range.count));
    ReadNumbers(reader, range, values, false, stop);
    return values;
}

std::vector<double> Channel::ReadPhysical(SampleRange range, std::stop_token stop) const
{
    std::vector<double> values;
    const ChannelReader reader(*m_file, *m_dg, *m_cg, *m_ch, stop, m_element);
    RequirePhysicalNumbers(reader);
    values.resize(reader.Group().ClipCount(range.first, range.count));
    if (reader.Decoder().IsNumeric()) {
        ReadNumbers(reader, range, values, true, stop);
        return values;
    }
    detail::ViewBuffer scratch;
    ForEachRecord(reader, range, values.size(), stop, [&](const std::byte* record, std::uint64_t index, std::size_t i) {
        values[i] = PhysicalOf(reader, record, index, scratch);
    });
    return values;
}

std::vector<std::string> Channel::ReadText(SampleRange range, std::stop_token stop) const
{
    const ChannelReader reader(*m_file, *m_dg, *m_cg, *m_ch, stop, m_element);
    const auto& decoder = reader.Decoder();
    if (decoder.Class() == ValueClass::Bytes) {
        NotAvailable(*m_ch, "byte array values have no text representation (use ReadBytes)");
    }
    std::vector<std::string> texts(reader.Group().ClipCount(range.first, range.count));
    detail::ViewBuffer scratch;
    const auto to_text = [](ConvertedValue&& value) -> std::string {
        if (auto* s = std::get_if<std::string>(&value)) {
            return std::move(*s);
        }
        if (const auto* d = std::get_if<double>(&value)) {
            return FormatNumber(*d);
        }
        return {};
    };
    ForEachRecord(reader, range, texts.size(), stop, [&](const std::byte* record, std::uint64_t index, std::size_t i) {
        if (decoder.IsNumeric()) {
            texts[i] = to_text(reader.Conversion().Convert(decoder.Raw(record, index)));
        } else {
            texts[i] = to_text(reader.Conversion().Convert(reader.Text(record, index, scratch)));
        }
    });
    return texts;
}

std::vector<std::vector<std::byte>> Channel::ReadBytes(SampleRange range, std::stop_token stop) const
{
    const ChannelReader reader(*m_file, *m_dg, *m_cg, *m_ch, stop, m_element);
    std::vector<std::vector<std::byte>> values(reader.Group().ClipCount(range.first, range.count));
    detail::ViewBuffer scratch;
    ForEachRecord(reader, range, values.size(), stop, [&](const std::byte* record, std::uint64_t index, std::size_t i) {
        const auto bytes = reader.Bytes(record, index, scratch);
        values[i].assign(bytes.begin(), bytes.end());
    });
    return values;
}

std::vector<std::uint8_t> Channel::ReadInvalid(SampleRange range, std::stop_token stop) const
{
    const ChannelReader reader(*m_file, *m_dg, *m_cg, *m_ch, stop, m_element);
    std::vector<std::uint8_t> invalid(reader.Group().ClipCount(range.first, range.count));
    ForEachRecord(reader, range, invalid.size(), stop,
                  [&](const std::byte* record, std::uint64_t index, std::size_t i) {
                      invalid[i] = reader.IsInvalid(record, index) ? 1U : 0U;
    });
    return invalid;
}

} // namespace mdf
