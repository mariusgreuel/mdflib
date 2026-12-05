//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/mdf4/writer.hpp"

#include <mdf/error.hpp>
#include <mdf/writer.hpp>

#include <utility>

namespace mdf {

// --- ConversionSpec -----------------------------------------------------------

ConversionSpec ConversionSpec::Linear(double offset, double factor, std::string unit)
{
    ConversionSpec cc;
    cc.type = ConversionType::Linear;
    cc.values = {offset, factor};
    cc.unit = std::move(unit);
    return cc;
}

ConversionSpec ConversionSpec::Rational(std::span<const double> p, std::string unit)
{
    ConversionSpec cc;
    cc.type = ConversionType::Rational;
    cc.values.assign(p.begin(), p.end());
    cc.unit = std::move(unit);
    return cc;
}

ConversionSpec ConversionSpec::Algebraic(std::string formula, std::string unit)
{
    ConversionSpec cc;
    cc.type = ConversionType::Algebraic;
    cc.formula = std::move(formula);
    cc.unit = std::move(unit);
    return cc;
}

ConversionSpec ConversionSpec::Table(std::span<const std::pair<double, double>> table, bool interpolate,
                                     std::string unit)
{
    ConversionSpec cc;
    cc.type = interpolate ? ConversionType::TableInterpolated : ConversionType::Table;
    for (const auto& [key, value] : table) {
        cc.values.push_back(key);
        cc.values.push_back(value);
    }
    cc.unit = std::move(unit);
    return cc;
}

ConversionSpec ConversionSpec::RangeToValue(std::span<const Range> ranges, double default_value, std::string unit)
{
    ConversionSpec cc;
    cc.type = ConversionType::ValueRangeToValue;
    for (const auto& r : ranges) {
        cc.values.insert(cc.values.end(), {r.min, r.max, r.value});
    }
    cc.values.push_back(default_value);
    cc.unit = std::move(unit);
    return cc;
}

ConversionSpec ConversionSpec::ValueToText(std::span<const std::pair<double, std::string>> table,
                                           std::optional<std::string> default_text)
{
    ConversionSpec cc;
    cc.type = ConversionType::ValueToText;
    for (const auto& [key, text] : table) {
        cc.values.push_back(key);
        cc.texts.emplace_back(text);
    }
    cc.texts.push_back(std::move(default_text));
    return cc;
}

ConversionSpec ConversionSpec::RangeToText(std::span<const TextRange> ranges, std::optional<std::string> default_text)
{
    ConversionSpec cc;
    cc.type = ConversionType::RangeToText;
    for (const auto& r : ranges) {
        cc.values.push_back(r.min);
        cc.values.push_back(r.max);
        cc.texts.emplace_back(r.text);
    }
    cc.texts.push_back(std::move(default_text));
    return cc;
}

ConversionSpec ConversionSpec::TextToValue(std::span<const std::pair<std::string, double>> table, double default_value)
{
    ConversionSpec cc;
    cc.type = ConversionType::TextToValue;
    for (const auto& [text, value] : table) {
        cc.texts.emplace_back(text);
        cc.values.push_back(value);
    }
    cc.values.push_back(default_value);
    return cc;
}

ConversionSpec ConversionSpec::TextToText(std::span<const std::pair<std::string, std::optional<std::string>>> table,
                                          std::optional<std::string> default_text)
{
    ConversionSpec cc;
    cc.type = ConversionType::TextToText;
    for (const auto& [input, output] : table) {
        cc.texts.emplace_back(input);
        cc.texts.push_back(output);
    }
    cc.texts.push_back(std::move(default_text));
    return cc;
}

// --- ChannelSpec --------------------------------------------------------------

ChannelSpec ChannelSpec::Time(std::string name)
{
    ChannelSpec spec;
    spec.name = std::move(name);
    spec.unit = "s";
    spec.type = ChannelType::Master;
    spec.syncType = SyncType::Time;
    spec.dataType = DataType::FloatLe;
    spec.bitCount = 64;
    return spec;
}

ChannelSpec ChannelSpec::VirtualTime(double interval, double offset, std::string name)
{
    ChannelSpec spec;
    spec.name = std::move(name);
    spec.unit = "s";
    spec.type = ChannelType::VirtualMaster;
    spec.syncType = SyncType::Time;
    spec.dataType = DataType::UnsignedLe;
    spec.bitCount = 0;
    spec.conversion = ConversionSpec::Linear(offset, interval);
    return spec;
}

ChannelSpec ChannelSpec::Numeric(std::string name, DataType type, std::uint32_t bit_count, std::string unit)
{
    ChannelSpec spec;
    spec.name = std::move(name);
    spec.unit = std::move(unit);
    spec.dataType = type;
    spec.bitCount = bit_count;
    return spec;
}

ChannelSpec ChannelSpec::Text(std::string name, std::uint32_t bytes)
{
    ChannelSpec spec;
    spec.name = std::move(name);
    spec.dataType = DataType::StringUtf8;
    spec.bitCount = bytes * 8U;
    return spec;
}

ChannelSpec ChannelSpec::Bytes(std::string name, std::uint32_t bytes)
{
    ChannelSpec spec;
    spec.name = std::move(name);
    spec.dataType = DataType::ByteArray;
    spec.bitCount = bytes * 8U;
    return spec;
}

// --- ChannelGroupWriter -------------------------------------------------------

std::size_t ChannelGroupWriter::AddChannel(const ChannelSpec& spec)
{
    return m_group->AddChannel(spec);
}

std::size_t ChannelGroupWriter::ChannelCount() const noexcept
{
    return m_group->ChannelCount();
}

void ChannelGroupWriter::SetValue(std::size_t channel, double raw)
{
    m_group->SetValue(channel, raw);
}

void ChannelGroupWriter::SetInteger(std::size_t channel, std::int64_t raw)
{
    m_group->SetInteger(channel, raw);
}

void ChannelGroupWriter::SetUnsigned(std::size_t channel, std::uint64_t raw)
{
    m_group->SetUnsigned(channel, raw);
}

void ChannelGroupWriter::SetText(std::size_t channel, std::string_view utf8)
{
    m_group->SetText(channel, utf8);
}

void ChannelGroupWriter::SetBytes(std::size_t channel, std::span<const std::byte> bytes)
{
    m_group->SetBytes(channel, bytes);
}

void ChannelGroupWriter::SetInvalid(std::size_t channel, bool invalid)
{
    m_group->SetInvalid(channel, invalid);
}

void ChannelGroupWriter::AppendRecord()
{
    m_group->AppendRecord();
}

void ChannelGroupWriter::AppendRecord(std::span<const double> values)
{
    m_group->AppendRecord(values);
}

std::uint64_t ChannelGroupWriter::RecordCount() const noexcept
{
    return m_group->RecordCount();
}

// --- Writer -------------------------------------------------------------------

Writer Writer::Create(const std::filesystem::path& path, const WriterOptions& options)
{
    return Writer(new detail::WriterImpl(path, options));
}

Writer::Writer(Writer&& other) noexcept : m_impl(std::exchange(other.m_impl, nullptr)) {}

Writer& Writer::operator=(Writer&& other) noexcept
{
    if (this != &other) {
        Writer discard(std::move(*this));
        m_impl = std::exchange(other.m_impl, nullptr);
    }
    return *this;
}

Writer::~Writer()
{
    if (m_impl == nullptr) {
        return;
    }
    try {
        if (!m_impl->IsFinalized() && !m_impl->HasFailed()) {
            m_impl->Finalize();
        }
    } catch (const std::exception& e) {
        m_impl->Diag().Error({}, "finalizing the MDF file in the destructor failed: {}", e.what());
    }
    delete m_impl;
}

Version Writer::Version() const noexcept
{
    return m_impl->FileVersion();
}

void Writer::SetStartTime(TimePoint time, bool local_time)
{
    m_impl->SetStartTime(time.time_since_epoch().count(), local_time);
}

void Writer::SetTimezone(std::chrono::minutes timezone_offset, std::chrono::minutes dst_offset)
{
    m_impl->SetTimezone(static_cast<std::int16_t>(timezone_offset.count()),
                        static_cast<std::int16_t>(dst_offset.count()));
}

void Writer::SetComment(std::string_view comment)
{
    m_impl->SetComment(comment);
}

void Writer::SetAuthor(std::string_view author)
{
    m_impl->SetProperty("author", author);
}

void Writer::SetDepartment(std::string_view department)
{
    m_impl->SetProperty("department", department);
}

void Writer::SetProject(std::string_view project)
{
    m_impl->SetProperty("project", project);
}

void Writer::SetSubject(std::string_view subject)
{
    m_impl->SetProperty("subject", subject);
}

void Writer::SetProperty(std::string_view name, std::string_view value)
{
    m_impl->SetProperty(name, value);
}

ChannelGroupWriter Writer::AddChannelGroup(std::string_view name, std::string_view comment)
{
    return m_impl->AddChannelGroup(name, comment, m_impl->Options().layout);
}

ChannelGroupWriter Writer::AddChannelGroup(std::string_view name, std::string_view comment, DataLayout layout)
{
    return m_impl->AddChannelGroup(name, comment, layout);
}

void Writer::Finalize()
{
    m_impl->Finalize();
}

bool Writer::IsFinalized() const noexcept
{
    return m_impl->IsFinalized();
}

} // namespace mdf
