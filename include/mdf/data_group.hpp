#pragma once

#include <mdf/channel.hpp>
#include <mdf/export.hpp>
#include <mdf/fwd.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace mdf {

/// A channel group: channels sharing one record layout and one time base.
class MDF_API ChannelGroup
{
public:
    /// Acquisition name (may be empty).
    [[nodiscard]] std::string_view name() const noexcept;
    [[nodiscard]] std::string_view comment() const noexcept;
    [[nodiscard]] std::string_view comment_xml() const noexcept;

    [[nodiscard]] std::uint64_t record_id() const noexcept;
    /// Number of samples (records) as stored in the file.
    [[nodiscard]] std::uint64_t sample_count() const noexcept;
    [[nodiscard]] std::uint16_t flags() const noexcept; ///< raw cg_flags
    /// True for a variable length signal data group (holds VLSD records only, no channels).
    [[nodiscard]] bool is_variable_length() const noexcept;
    [[nodiscard]] std::uint32_t data_bytes() const noexcept;
    [[nodiscard]] std::uint32_t invalidation_bytes() const noexcept;

    [[nodiscard]] std::size_t channel_count() const noexcept;
    /// Throws mdf::Error(errc::out_of_range) if index >= channel_count().
    [[nodiscard]] Channel channel(std::size_t index) const;
    [[nodiscard]] std::vector<Channel> channels() const;
    /// The master (time) channel, preferring sync type "time" if several exist.
    [[nodiscard]] std::optional<Channel> master() const noexcept;
    [[nodiscard]] std::optional<Channel> find_channel(std::string_view name) const noexcept;
    [[nodiscard]] std::optional<SourceInfo> source() const noexcept;

private:
    friend struct detail::Access;
    ChannelGroup(const detail::model::File* file, const detail::model::ChannelGroup* cg) noexcept
        : file_(file), cg_(cg)
    {}

    const detail::model::File* file_;
    const detail::model::ChannelGroup* cg_;
};

/// A data group: one data block shared by one (sorted) or several (unsorted)
/// channel groups.
class MDF_API DataGroup
{
public:
    [[nodiscard]] std::string_view comment() const noexcept;
    [[nodiscard]] std::string_view comment_xml() const noexcept;
    /// Size of the record ID in bytes (0, 1, 2, 4 or 8).
    [[nodiscard]] std::uint8_t record_id_size() const noexcept;
    /// True if the data group holds at most one channel group (no record IDs needed).
    [[nodiscard]] bool is_sorted() const noexcept;

    [[nodiscard]] std::size_t channel_group_count() const noexcept;
    /// Throws mdf::Error(errc::out_of_range) if index >= channel_group_count().
    [[nodiscard]] ChannelGroup channel_group(std::size_t index) const;
    [[nodiscard]] std::vector<ChannelGroup> channel_groups() const;

private:
    friend struct detail::Access;
    DataGroup(const detail::model::File* file, const detail::model::DataGroup* dg) noexcept : file_(file), dg_(dg) {}

    const detail::model::File* file_;
    const detail::model::DataGroup* dg_;
};

} // namespace mdf
