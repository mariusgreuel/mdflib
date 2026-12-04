//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <mdf/error.hpp>
#include <mdf/file.hpp>

#include "detail/access.hpp"
#include "detail/file_impl.hpp"

#include <format>
#include <utility>

namespace mdf {

namespace {

TimePoint ToTimePoint(std::int64_t ns) noexcept
{
    return TimePoint(std::chrono::nanoseconds(ns));
}

std::optional<std::chrono::minutes> ToMinutes(const std::optional<std::int16_t>& m) noexcept
{
    return m ? std::optional<std::chrono::minutes>(std::chrono::minutes(*m)) : std::nullopt;
}

std::string_view FindProperty(const detail::model::Header& h, std::string_view name) noexcept
{
    for (const auto& [key, value] : h.properties) {
        if (key == name) {
            return value;
        }
    }
    return {};
}

} // namespace

// --- Header -------------------------------------------------------------------

TimePoint Header::StartTime() const noexcept
{
    return ToTimePoint(m_h->startTimeNs);
}
bool Header::IsLocalTime() const noexcept
{
    return m_h->localTime;
}
std::optional<std::chrono::minutes> Header::TimezoneOffset() const noexcept
{
    return ToMinutes(m_h->tzOffsetMin);
}
std::optional<std::chrono::minutes> Header::DstOffset() const noexcept
{
    return ToMinutes(m_h->dstOffsetMin);
}
std::uint8_t Header::TimeQualityClass() const noexcept
{
    return m_h->timeClass;
}
std::optional<double> Header::StartAngle() const noexcept
{
    return m_h->startAngleRad;
}
std::optional<double> Header::StartDistance() const noexcept
{
    return m_h->startDistanceM;
}
std::string_view Header::Comment() const noexcept
{
    return m_h->comment.text;
}
std::string_view Header::CommentXml() const noexcept
{
    return m_h->comment.xml;
}
std::string_view Header::Author() const noexcept
{
    return FindProperty(*m_h, "author");
}
std::string_view Header::Department() const noexcept
{
    return FindProperty(*m_h, "department");
}
std::string_view Header::Project() const noexcept
{
    return FindProperty(*m_h, "project");
}
std::string_view Header::Subject() const noexcept
{
    return FindProperty(*m_h, "subject");
}

std::optional<std::string_view> Header::Property(std::string_view name) const noexcept
{
    for (const auto& [key, value] : m_h->properties) {
        if (key == name) {
            return std::string_view(value);
        }
    }
    return std::nullopt;
}

// --- HistoryEntry -------------------------------------------------------------

TimePoint HistoryEntry::Time() const noexcept
{
    return ToTimePoint(m_e->timeNs);
}
bool HistoryEntry::IsLocalTime() const noexcept
{
    return m_e->localTime;
}
std::optional<std::chrono::minutes> HistoryEntry::TimezoneOffset() const noexcept
{
    return ToMinutes(m_e->tzOffsetMin);
}
std::optional<std::chrono::minutes> HistoryEntry::DstOffset() const noexcept
{
    return ToMinutes(m_e->dstOffsetMin);
}
std::string_view HistoryEntry::Comment() const noexcept
{
    return m_e->comment.text;
}
std::string_view HistoryEntry::CommentXml() const noexcept
{
    return m_e->comment.xml;
}
std::string_view HistoryEntry::ToolId() const noexcept
{
    return m_e->toolId;
}
std::string_view HistoryEntry::ToolVendor() const noexcept
{
    return m_e->toolVendor;
}
std::string_view HistoryEntry::ToolVersion() const noexcept
{
    return m_e->toolVersion;
}
std::string_view HistoryEntry::UserName() const noexcept
{
    return m_e->userName;
}

// --- File ---------------------------------------------------------------------

File File::Open(const std::filesystem::path& path, const OpenOptions& options, std::stop_token stop)
{
    return File(detail::OpenFile(path, options, std::move(stop)).release());
}

File::File(File&& other) noexcept : m_impl(std::exchange(other.m_impl, nullptr)) {}

File& File::operator=(File&& other) noexcept
{
    if (this != &other) {
        delete m_impl;
        m_impl = std::exchange(other.m_impl, nullptr);
    }
    return *this;
}

File::~File()
{
    delete m_impl;
}

const std::filesystem::path& File::Path() const noexcept
{
    return m_impl->source->Path();
}
Version File::Version() const noexcept
{
    return m_impl->model.version;
}
std::string_view File::VersionString() const noexcept
{
    return m_impl->model.versionString;
}
std::string_view File::ProgramId() const noexcept
{
    return m_impl->model.programId;
}
bool File::IsFinalized() const noexcept
{
    return m_impl->model.finalized;
}
std::uint16_t File::UnfinalizedFlags() const noexcept
{
    return m_impl->model.unfinalizedFlags;
}
std::uint16_t File::CustomUnfinalizedFlags() const noexcept
{
    return m_impl->model.customUnfinalizedFlags;
}

Header File::Header() const noexcept
{
    return detail::Access::Make<mdf::Header>(&m_impl->model.header);
}

std::vector<HistoryEntry> File::History() const
{
    std::vector<HistoryEntry> result;
    result.reserve(m_impl->model.history.size());
    for (const auto& e : m_impl->model.history) {
        result.push_back(detail::Access::Make<mdf::HistoryEntry>(&e));
    }
    return result;
}

std::size_t File::DataGroupCount() const noexcept
{
    return m_impl->model.dataGroups.size();
}

DataGroup File::DataGroup(std::size_t index) const
{
    const auto& groups = m_impl->model.dataGroups;
    if (index >= groups.size()) {
        throw Error(errc::OutOfRange, std::format("data group index {} out of range (count {})", index, groups.size()));
    }
    return detail::Access::Make<mdf::DataGroup>(m_impl, &groups[index]);
}

std::vector<DataGroup> File::DataGroups() const
{
    std::vector<mdf::DataGroup> result;
    result.reserve(m_impl->model.dataGroups.size());
    for (const auto& dg : m_impl->model.dataGroups) {
        result.push_back(detail::Access::Make<mdf::DataGroup>(m_impl, &dg));
    }
    return result;
}

std::optional<Channel> File::FindChannel(std::string_view name) const noexcept
{
    for (const auto& dg : m_impl->model.dataGroups) {
        for (const auto& cg : dg.channelGroups) {
            for (const auto& ch : cg.channels) {
                if (ch.name == name) {
                    return detail::Access::Make<mdf::Channel>(m_impl, &dg, &cg, &ch);
                }
            }
        }
    }
    return std::nullopt;
}

} // namespace mdf
