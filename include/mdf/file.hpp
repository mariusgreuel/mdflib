//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <mdf/data_group.hpp>
#include <mdf/export.hpp>
#include <mdf/fwd.hpp>
#include <mdf/types.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string_view>
#include <vector>

namespace mdf {

class Logger;

/// Absolute time with nanosecond resolution.
using TimePoint = std::chrono::time_point<std::chrono::system_clock, std::chrono::nanoseconds>;

struct OpenOptions
{
    /// Receives warnings about unknown or invalid content. Not owned; must
    /// outlive the File. nullptr discards diagnostics.
    Logger* logger = nullptr;
    IoMode ioMode = IoMode::Automatic;
    /// Memory budget (bytes) for decompressed data blocks kept for reuse by all
    /// readers of the file. 0 disables caching.
    std::size_t blockCacheSize = std::size_t{64} << 20U;
};

/// File header information (MDF 4 HDBLOCK / MDF 3 HDBLOCK).
class MDF_API Header
{
public:
    /// Start of the measurement. UTC, unless IsLocalTime() is true.
    [[nodiscard]] TimePoint StartTime() const noexcept;
    [[nodiscard]] bool IsLocalTime() const noexcept;
    [[nodiscard]] std::optional<std::chrono::minutes> TimezoneOffset() const noexcept;
    [[nodiscard]] std::optional<std::chrono::minutes> DstOffset() const noexcept;
    [[nodiscard]] std::uint8_t TimeQualityClass() const noexcept;
    [[nodiscard]] std::optional<double> StartAngle() const noexcept;    ///< radians
    [[nodiscard]] std::optional<double> StartDistance() const noexcept; ///< meters

    [[nodiscard]] std::string_view Comment() const noexcept;
    [[nodiscard]] std::string_view CommentXml() const noexcept;
    [[nodiscard]] std::string_view Author() const noexcept;
    [[nodiscard]] std::string_view Department() const noexcept;
    [[nodiscard]] std::string_view Project() const noexcept;
    [[nodiscard]] std::string_view Subject() const noexcept;
    /// A property from <common_properties> of the header comment.
    [[nodiscard]] std::optional<std::string_view> Property(std::string_view name) const noexcept;

private:
    friend struct detail::Access;
    explicit Header(const detail::model::Header* h) noexcept : m_h(h) {}

    const detail::model::Header* m_h;
};

/// One entry of the file history (MDF 4 FHBLOCK).
class MDF_API HistoryEntry
{
public:
    [[nodiscard]] TimePoint Time() const noexcept;
    [[nodiscard]] bool IsLocalTime() const noexcept;
    [[nodiscard]] std::optional<std::chrono::minutes> TimezoneOffset() const noexcept;
    [[nodiscard]] std::optional<std::chrono::minutes> DstOffset() const noexcept;
    [[nodiscard]] std::string_view Comment() const noexcept;
    [[nodiscard]] std::string_view CommentXml() const noexcept;
    [[nodiscard]] std::string_view ToolId() const noexcept;
    [[nodiscard]] std::string_view ToolVendor() const noexcept;
    [[nodiscard]] std::string_view ToolVersion() const noexcept;
    [[nodiscard]] std::string_view UserName() const noexcept;

private:
    friend struct detail::Access;
    explicit HistoryEntry(const detail::model::HistoryEntry* e) noexcept : m_e(e) {}

    const detail::model::HistoryEntry* m_e;
};

/// An open MDF file (read access). Move-only.
///
/// All const member functions may be called concurrently. Handles obtained
/// from a File (DataGroup, Channel, ...) remain valid while the File, or a
/// File it was moved into, is alive. Calling members of a moved-from File is
/// undefined.
class MDF_API File
{
public:
    /// Opens a file and parses its metadata.
    /// Throws mdf::Error on fatal errors (I/O, not an MDF file, unsupported
    /// version, broken block structure) and mdf::OperationCancelled.
    [[nodiscard]] static File Open(const std::filesystem::path& path, const OpenOptions& options = {},
                                   std::stop_token stop = {});

    File(File&& other) noexcept;
    File& operator=(File&& other) noexcept;
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    ~File();

    [[nodiscard]] const std::filesystem::path& Path() const noexcept;
    [[nodiscard]] mdf::Version Version() const noexcept;
    [[nodiscard]] std::string_view VersionString() const noexcept;
    [[nodiscard]] std::string_view ProgramId() const noexcept;
    [[nodiscard]] bool IsFinalized() const noexcept;
    [[nodiscard]] std::uint16_t UnfinalizedFlags() const noexcept;
    [[nodiscard]] std::uint16_t CustomUnfinalizedFlags() const noexcept;

    [[nodiscard]] mdf::Header Header() const noexcept;
    [[nodiscard]] std::vector<HistoryEntry> History() const;

    [[nodiscard]] std::size_t DataGroupCount() const noexcept;
    /// Throws mdf::Error(errc::OutOfRange) if index >= DataGroupCount().
    [[nodiscard]] mdf::DataGroup DataGroup(std::size_t index) const;
    [[nodiscard]] std::vector<mdf::DataGroup> DataGroups() const;

    /// First channel with this name in any channel group.
    [[nodiscard]] std::optional<mdf::Channel> FindChannel(std::string_view name) const noexcept;

private:
    friend struct detail::Access;
    explicit File(detail::FileImpl* impl) noexcept : m_impl(impl) {}

    detail::FileImpl* m_impl;
};

} // namespace mdf
