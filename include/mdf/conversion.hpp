#pragma once

#include <mdf/export.hpp>
#include <mdf/fwd.hpp>
#include <mdf/types.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace mdf {

/// A conversion rule (MDF 4 CCBLOCK / MDF 3 CCBLOCK) as stored in the file.
/// The meaning of values() and the references depends on type(); see the MDF
/// specification. Evaluation of conversions is added in a later milestone.
class MDF_API Conversion
{
public:
    [[nodiscard]] ConversionType type() const noexcept;
    [[nodiscard]] std::string_view name() const noexcept;
    [[nodiscard]] std::string_view unit() const noexcept;
    [[nodiscard]] std::string_view comment() const noexcept;
    [[nodiscard]] std::string_view comment_xml() const noexcept;
    [[nodiscard]] std::optional<std::uint8_t> precision() const noexcept;
    [[nodiscard]] std::optional<std::pair<double, double>> physical_range() const noexcept;

    /// Numeric parameters (cc_val); empty for bitfield_text.
    [[nodiscard]] std::span<const double> values() const noexcept;
    /// Bit masks (cc_val as UINT64) for bitfield_text; empty otherwise.
    [[nodiscard]] std::span<const std::uint64_t> bit_masks() const noexcept;

    /// Number of references (cc_ref). A reference is NIL, a text, or a conversion.
    [[nodiscard]] std::size_t reference_count() const noexcept;
    [[nodiscard]] std::optional<std::string_view> reference_text(std::size_t index) const noexcept;
    [[nodiscard]] std::optional<Conversion> reference_conversion(std::size_t index) const noexcept;

    /// The formula of an algebraic conversion; empty otherwise.
    [[nodiscard]] std::string_view formula() const noexcept;
    [[nodiscard]] std::optional<Conversion> inverse() const noexcept;

private:
    friend struct detail::Access;
    Conversion(const detail::model::File* file, const detail::model::Conversion* cc) noexcept : file_(file), cc_(cc) {}

    const detail::model::File* file_;
    const detail::model::Conversion* cc_;
};

} // namespace mdf
