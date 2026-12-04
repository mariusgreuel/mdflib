//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <mdf/export.hpp>
#include <mdf/fwd.hpp>
#include <mdf/types.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace mdf {

/// Result of a conversion: no value (undefined, e.g. a NIL entry in a text
/// table), a number, or a text.
using ConvertedValue = std::variant<std::monostate, double, std::string>;

/// A conversion rule (MDF 4 CCBLOCK / MDF 3 CCBLOCK) as stored in the file.
/// The meaning of Values() and the references depends on Type(); see the MDF
/// specification.
class MDF_API Conversion
{
public:
    [[nodiscard]] ConversionType Type() const noexcept;
    [[nodiscard]] std::string_view Name() const noexcept;
    [[nodiscard]] std::string_view Unit() const noexcept;
    [[nodiscard]] std::string_view Comment() const noexcept;
    [[nodiscard]] std::string_view CommentXml() const noexcept;
    [[nodiscard]] std::optional<std::uint8_t> Precision() const noexcept;
    [[nodiscard]] std::optional<std::pair<double, double>> PhysicalRange() const noexcept;

    /// Numeric parameters (cc_val); empty for bitfield_text.
    [[nodiscard]] std::span<const double> Values() const noexcept;
    /// Bit masks (cc_val as UINT64) for bitfield_text; empty otherwise.
    [[nodiscard]] std::span<const std::uint64_t> BitMasks() const noexcept;

    /// Number of references (cc_ref). A reference is NIL, a text, or a conversion.
    [[nodiscard]] std::size_t ReferenceCount() const noexcept;
    [[nodiscard]] std::optional<std::string_view> ReferenceText(std::size_t index) const noexcept;
    [[nodiscard]] std::optional<Conversion> ReferenceConversion(std::size_t index) const noexcept;

    /// The formula of an algebraic conversion; empty otherwise.
    [[nodiscard]] std::string_view Formula() const noexcept;
    [[nodiscard]] std::optional<Conversion> Inverse() const noexcept;

    /// Converts a single raw value (floating-point range semantics for range
    /// look-ups). Prepares the conversion on every call; for bulk conversion
    /// read the channel's physical values instead.
    [[nodiscard]] ConvertedValue Convert(double raw) const;
    /// Converts a raw string (text to value / text to text conversions).
    [[nodiscard]] ConvertedValue Convert(std::string_view raw) const;

private:
    friend struct detail::Access;
    Conversion(const detail::model::File* file, const detail::model::Conversion* cc) noexcept : m_file(file), m_cc(cc)
    {}

    const detail::model::File* m_file;
    const detail::model::Conversion* m_cc;
};

} // namespace mdf
