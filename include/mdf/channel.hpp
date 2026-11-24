#pragma once

#include <mdf/conversion.hpp>
#include <mdf/export.hpp>
#include <mdf/fwd.hpp>
#include <mdf/types.hpp>

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace mdf {

/// Source of a channel or channel group (MDF 4 SIBLOCK / MDF 3 CEBLOCK).
class MDF_API SourceInfo
{
public:
    [[nodiscard]] std::string_view name() const noexcept;
    [[nodiscard]] std::string_view path() const noexcept;
    [[nodiscard]] std::string_view comment() const noexcept;
    [[nodiscard]] SourceType type() const noexcept;
    [[nodiscard]] BusType bus_type() const noexcept;
    [[nodiscard]] bool is_simulated() const noexcept;

private:
    friend struct detail::Access;
    explicit SourceInfo(const detail::model::SourceInfo* si) noexcept : si_(si) {}

    const detail::model::SourceInfo* si_;
};

/// A channel (signal) of a channel group.
class MDF_API Channel
{
public:
    [[nodiscard]] std::string_view name() const noexcept;
    /// Physical unit: the channel's own unit, or the conversion's unit if the
    /// channel has none.
    [[nodiscard]] std::string_view unit() const noexcept;
    [[nodiscard]] std::string_view comment() const noexcept;
    [[nodiscard]] std::string_view comment_xml() const noexcept;

    [[nodiscard]] ChannelType type() const noexcept;
    [[nodiscard]] SyncType sync_type() const noexcept;
    [[nodiscard]] DataType data_type() const noexcept;
    [[nodiscard]] bool is_master() const noexcept; ///< master or virtual master

    /// Position in the record (relative to the record data, after the record ID).
    [[nodiscard]] std::uint32_t byte_offset() const noexcept;
    [[nodiscard]] std::uint8_t bit_offset() const noexcept;
    [[nodiscard]] std::uint32_t bit_count() const noexcept;

    [[nodiscard]] std::uint32_t flags() const noexcept; ///< raw cn_flags
    [[nodiscard]] bool all_values_invalid() const noexcept;
    [[nodiscard]] bool has_invalidation_bit() const noexcept;
    /// Bit position within the invalidation bytes (valid if has_invalidation_bit()).
    [[nodiscard]] std::uint32_t invalidation_bit_position() const noexcept;

    [[nodiscard]] std::optional<std::uint8_t> precision() const noexcept;
    [[nodiscard]] std::optional<std::pair<double, double>> value_range() const noexcept;
    [[nodiscard]] std::optional<std::pair<double, double>> limits() const noexcept;
    [[nodiscard]] std::optional<std::pair<double, double>> extended_limits() const noexcept;

    [[nodiscard]] std::optional<Conversion> conversion() const noexcept;
    [[nodiscard]] std::optional<SourceInfo> source() const noexcept;

private:
    friend struct detail::Access;
    Channel(const detail::model::File* file, const detail::model::Channel* ch) noexcept : file_(file), ch_(ch) {}

    const detail::model::File* file_;
    const detail::model::Channel* ch_;
};

} // namespace mdf
