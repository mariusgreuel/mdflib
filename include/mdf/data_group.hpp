//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <mdf/channel.hpp>
#include <mdf/export.hpp>
#include <mdf/fwd.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stop_token>
#include <string_view>
#include <vector>

namespace mdf {

/// A channel group: channels sharing one record layout and one time base.
class MDF_API ChannelGroup
{
public:
    /// Acquisition name (may be empty).
    [[nodiscard]] std::string_view Name() const noexcept;
    [[nodiscard]] std::string_view Comment() const noexcept;
    [[nodiscard]] std::string_view CommentXml() const noexcept;

    [[nodiscard]] std::uint64_t RecordId() const noexcept;
    /// Number of samples (records) as stored in the file.
    [[nodiscard]] std::uint64_t SampleCount() const noexcept;
    [[nodiscard]] std::uint16_t Flags() const noexcept; ///< raw cg_flags
    /// True for a variable length signal data group (holds VLSD records only, no channels).
    [[nodiscard]] bool IsVariableLength() const noexcept;
    [[nodiscard]] std::uint32_t DataBytes() const noexcept;
    [[nodiscard]] std::uint32_t InvalidationBytes() const noexcept;

    [[nodiscard]] std::size_t ChannelCount() const noexcept;
    /// Throws mdf::Error(errc::OutOfRange) if index >= ChannelCount().
    [[nodiscard]] mdf::Channel Channel(std::size_t index) const;
    [[nodiscard]] std::vector<mdf::Channel> Channels() const;
    /// The master (time) channel, preferring sync type "time" if several exist.
    /// A group with a remote master (column-oriented storage) has the master
    /// of its main group.
    [[nodiscard]] std::optional<mdf::Channel> Master() const noexcept;
    /// The main group of the logical group this group belongs to (MDF 4.2
    /// remote master, cg_cg_master); nullopt if this group is not linked to one.
    /// All groups of a logical group have the same samples.
    [[nodiscard]] std::optional<mdf::ChannelGroup> MainGroup() const noexcept;
    [[nodiscard]] std::optional<mdf::Channel> FindChannel(std::string_view name) const noexcept;
    [[nodiscard]] std::optional<SourceInfo> Source() const noexcept;

    /// Samples whose master value (physical, e.g. seconds) lies in
    /// [begin, end). For a non-decreasing master this is a binary search of
    /// O(log n) record reads. If the probes reveal that the master is not
    /// monotonic (or contains NaN), all samples are scanned and a warning is
    /// logged; the result then spans from the first to the last sample in the
    /// interval. An empty result has count 0 and first = the insertion point.
    /// Throws errc::InvalidArgument if the group has no numeric master.
    [[nodiscard]] SampleRange FindSampleRange(double begin, double end, std::stop_token stop = {}) const;

    /// True if both handles refer to the same channel group of the same file.
    friend bool operator==(const ChannelGroup&, const ChannelGroup&) noexcept = default;

private:
    friend struct detail::Access;
    ChannelGroup(const detail::FileImpl* file, const detail::model::DataGroup* dg,
                 const detail::model::ChannelGroup* cg) noexcept
        : m_file(file), m_dg(dg), m_cg(cg)
    {}

    const detail::FileImpl* m_file;
    const detail::model::DataGroup* m_dg;
    const detail::model::ChannelGroup* m_cg;
};

/// A data group: one data block shared by one (sorted) or several (unsorted)
/// channel groups.
class MDF_API DataGroup
{
public:
    [[nodiscard]] std::string_view Comment() const noexcept;
    [[nodiscard]] std::string_view CommentXml() const noexcept;
    /// Size of the record ID in bytes (0, 1, 2, 4 or 8).
    [[nodiscard]] std::uint8_t RecordIdSize() const noexcept;
    /// True if the data group holds records of one kind only (no record IDs needed).
    [[nodiscard]] bool IsSorted() const noexcept;

    [[nodiscard]] std::size_t ChannelGroupCount() const noexcept;
    /// Throws mdf::Error(errc::OutOfRange) if index >= ChannelGroupCount().
    [[nodiscard]] mdf::ChannelGroup ChannelGroup(std::size_t index) const;
    [[nodiscard]] std::vector<mdf::ChannelGroup> ChannelGroups() const;

    /// True if both handles refer to the same data group of the same file.
    friend bool operator==(const DataGroup&, const DataGroup&) noexcept = default;

private:
    friend struct detail::Access;
    DataGroup(const detail::FileImpl* file, const detail::model::DataGroup* dg) noexcept : m_file(file), m_dg(dg) {}

    const detail::FileImpl* m_file;
    const detail::model::DataGroup* m_dg;
};

} // namespace mdf
