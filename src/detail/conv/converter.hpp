//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Evaluation of conversion rules (MDF 4 CCBLOCK semantics, ASAM MDF 4.3
// section 6.17). A Converter is built once per conversion and is immutable
// afterwards, hence safe to share between threads.

#include <mdf/conversion.hpp>

#include "detail/conv/formula.hpp"
#include "detail/model/model.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>

namespace mdf::detail {

class Diagnostics;

/// Result of a conversion (see mdf::ConvertedValue).
using ConvertedValue = mdf::ConvertedValue;

class Converter
{
public:
    /// Identity conversion.
    Converter() = default;

    /// Compiles conversion `index` of `file` (and all nested conversions).
    /// `integer_input` selects the range semantics for value-range lookups
    /// (key_min <= x <= key_max for integers, key_min <= x < key_max otherwise).
    /// Invalid formulas are logged and evaluate to NaN.
    Converter(const model::File& file, model::Index index, bool integer_input, const Diagnostics& diagnostics);

    /// True if every result is a number (no text lookup involved).
    [[nodiscard]] bool IsNumeric() const noexcept { return m_numeric; }
    [[nodiscard]] bool IsIdentity() const noexcept { return m_root == model::no_index; }

    /// Numeric result; NaN for text or undefined results.
    [[nodiscard]] double ToDouble(double raw) const;
    /// ToDouble for `count` values (in and out may be the same array).
    void ToDoubleBulk(const double* raw, double* out, std::size_t count) const;
    [[nodiscard]] ConvertedValue Convert(double raw) const;
    /// For string channels (text to value / text to text); otherwise the text
    /// is returned unchanged.
    [[nodiscard]] ConvertedValue Convert(std::string_view raw) const;

private:
    [[nodiscard]] ConvertedValue Eval(model::Index index, double raw, int depth) const;
    [[nodiscard]] ConvertedValue EvalRef(const model::ConversionRef& ref, double raw, int depth) const;
    [[nodiscard]] ConvertedValue EvalText(model::Index index, std::string_view raw, int depth) const;
    void Compile(model::Index index, const Diagnostics& diagnostics, int depth);

    const model::File* m_file = nullptr;
    model::Index m_root = model::no_index;
    bool m_integerInput = false;
    bool m_numeric = true;
    std::unordered_map<model::Index, std::shared_ptr<const Formula>> m_formulas;
};

} // namespace mdf::detail
