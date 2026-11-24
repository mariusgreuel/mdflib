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
    [[nodiscard]] std::string_view Name() const noexcept;
    [[nodiscard]] std::string_view Path() const noexcept;
    [[nodiscard]] std::string_view Comment() const noexcept;
    [[nodiscard]] SourceType Type() const noexcept;
    [[nodiscard]] mdf::BusType BusType() const noexcept;
    [[nodiscard]] bool IsSimulated() const noexcept;

private:
    friend struct detail::Access;
    explicit SourceInfo(const detail::model::SourceInfo* si) noexcept : m_si(si) {}

    const detail::model::SourceInfo* m_si;
};

/// A channel (signal) of a channel group.
class MDF_API Channel
{
public:
    [[nodiscard]] std::string_view Name() const noexcept;
    /// Physical unit: the channel's own unit, or the conversion's unit if the
    /// channel has none.
    [[nodiscard]] std::string_view Unit() const noexcept;
    [[nodiscard]] std::string_view Comment() const noexcept;
    [[nodiscard]] std::string_view CommentXml() const noexcept;

    [[nodiscard]] ChannelType Type() const noexcept;
    [[nodiscard]] mdf::SyncType SyncType() const noexcept;
    [[nodiscard]] mdf::DataType DataType() const noexcept;
    [[nodiscard]] bool IsMaster() const noexcept; ///< master or virtual master

    /// Position in the record (relative to the record data, after the record ID).
    [[nodiscard]] std::uint32_t ByteOffset() const noexcept;
    [[nodiscard]] std::uint8_t BitOffset() const noexcept;
    [[nodiscard]] std::uint32_t BitCount() const noexcept;

    [[nodiscard]] std::uint32_t Flags() const noexcept; ///< raw cn_flags
    [[nodiscard]] bool AllValuesInvalid() const noexcept;
    [[nodiscard]] bool HasInvalidationBit() const noexcept;
    /// Bit position within the invalidation bytes (valid if HasInvalidationBit()).
    [[nodiscard]] std::uint32_t InvalidationBitPosition() const noexcept;

    [[nodiscard]] std::optional<std::uint8_t> Precision() const noexcept;
    [[nodiscard]] std::optional<std::pair<double, double>> ValueRange() const noexcept;
    [[nodiscard]] std::optional<std::pair<double, double>> Limits() const noexcept;
    [[nodiscard]] std::optional<std::pair<double, double>> ExtendedLimits() const noexcept;

    [[nodiscard]] std::optional<mdf::Conversion> Conversion() const noexcept;
    [[nodiscard]] std::optional<SourceInfo> Source() const noexcept;

private:
    friend struct detail::Access;
    Channel(const detail::model::File* file, const detail::model::Channel* ch) noexcept : m_file(file), m_ch(ch) {}

    const detail::model::File* m_file;
    const detail::model::Channel* m_ch;
};

} // namespace mdf
