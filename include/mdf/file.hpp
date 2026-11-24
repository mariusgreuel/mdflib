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
    IoMode io_mode = IoMode::automatic;
};

/// File header information (MDF 4 HDBLOCK / MDF 3 HDBLOCK).
class MDF_API Header
{
public:
    /// Start of the measurement. UTC, unless is_local_time() is true.
    [[nodiscard]] TimePoint start_time() const noexcept;
    [[nodiscard]] bool is_local_time() const noexcept;
    [[nodiscard]] std::optional<std::chrono::minutes> timezone_offset() const noexcept;
    [[nodiscard]] std::optional<std::chrono::minutes> dst_offset() const noexcept;
    [[nodiscard]] std::uint8_t time_quality_class() const noexcept;
    [[nodiscard]] std::optional<double> start_angle() const noexcept;    ///< radians
    [[nodiscard]] std::optional<double> start_distance() const noexcept; ///< meters

    [[nodiscard]] std::string_view comment() const noexcept;
    [[nodiscard]] std::string_view comment_xml() const noexcept;
    [[nodiscard]] std::string_view author() const noexcept;
    [[nodiscard]] std::string_view department() const noexcept;
    [[nodiscard]] std::string_view project() const noexcept;
    [[nodiscard]] std::string_view subject() const noexcept;
    /// A property from <common_properties> of the header comment.
    [[nodiscard]] std::optional<std::string_view> property(std::string_view name) const noexcept;

private:
    friend struct detail::Access;
    explicit Header(const detail::model::Header* h) noexcept : h_(h) {}

    const detail::model::Header* h_;
};

/// One entry of the file history (MDF 4 FHBLOCK).
class MDF_API HistoryEntry
{
public:
    [[nodiscard]] TimePoint time() const noexcept;
    [[nodiscard]] bool is_local_time() const noexcept;
    [[nodiscard]] std::optional<std::chrono::minutes> timezone_offset() const noexcept;
    [[nodiscard]] std::optional<std::chrono::minutes> dst_offset() const noexcept;
    [[nodiscard]] std::string_view comment() const noexcept;
    [[nodiscard]] std::string_view comment_xml() const noexcept;
    [[nodiscard]] std::string_view tool_id() const noexcept;
    [[nodiscard]] std::string_view tool_vendor() const noexcept;
    [[nodiscard]] std::string_view tool_version() const noexcept;
    [[nodiscard]] std::string_view user_name() const noexcept;

private:
    friend struct detail::Access;
    explicit HistoryEntry(const detail::model::HistoryEntry* e) noexcept : e_(e) {}

    const detail::model::HistoryEntry* e_;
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
    [[nodiscard]] static File open(const std::filesystem::path& path, const OpenOptions& options = {},
                                   std::stop_token stop = {});

    File(File&& other) noexcept;
    File& operator=(File&& other) noexcept;
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    ~File();

    [[nodiscard]] const std::filesystem::path& path() const noexcept;
    [[nodiscard]] Version version() const noexcept;
    [[nodiscard]] std::string_view version_string() const noexcept;
    [[nodiscard]] std::string_view program_id() const noexcept;
    [[nodiscard]] bool is_finalized() const noexcept;
    [[nodiscard]] std::uint16_t unfinalized_flags() const noexcept;
    [[nodiscard]] std::uint16_t custom_unfinalized_flags() const noexcept;

    [[nodiscard]] Header header() const noexcept;
    [[nodiscard]] std::vector<HistoryEntry> history() const;

    [[nodiscard]] std::size_t data_group_count() const noexcept;
    /// Throws mdf::Error(errc::out_of_range) if index >= data_group_count().
    [[nodiscard]] DataGroup data_group(std::size_t index) const;
    [[nodiscard]] std::vector<DataGroup> data_groups() const;

    /// First channel with this name in any channel group.
    [[nodiscard]] std::optional<Channel> find_channel(std::string_view name) const noexcept;

private:
    explicit File(detail::FileImpl* impl) noexcept : impl_(impl) {}

    detail::FileImpl* impl_;
};

} // namespace mdf
