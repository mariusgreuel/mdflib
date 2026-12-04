//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Evaluator for algebraic conversion formulas (MDF 4 cc_type 3, MDF 3
// formula conversion). The syntax is the C-like subset of the ASAM
// MCD-2 MC FORMULA / General Expression Syntax that occurs in practice:
//
//   variable    X, x, X1, x1 (the raw value)
//   literals    decimal and floating-point numbers, 0x hexadecimal
//   operators   (lowest to highest precedence)
//               ||   &&   |   ^ (bitwise xor)   &   == !=   < <= > >=
//               << >>   + -   * / %   unary - + ! ~
//   functions   abs sqrt exp ln log (base 10) log10 pow(a,b) sin cos tan
//               asin acos atan atan2(y,x) sinh cosh tanh floor ceil
//               min(a,b) max(a,b)
//
// Bitwise operators work on the values truncated to 64-bit integers;
// comparison and logical operators yield 1 or 0.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mdf::detail {

class Formula
{
public:
    /// Parses a formula. Throws mdf::Error(errc::FormatError) describing the
    /// position of a syntax error.
    [[nodiscard]] static Formula Parse(std::string_view text);

    /// Evaluates the formula for raw value x. Domain errors yield NaN/Inf.
    [[nodiscard]] double Evaluate(double x) const noexcept;

    [[nodiscard]] const std::string& Text() const noexcept { return m_text; }

    enum class Op : std::uint8_t
    {
        Constant,
        Variable,
        Negate,
        Plus,
        Not,
        BitNot,
        Add,
        Subtract,
        Multiply,
        Divide,
        Modulo,
        ShiftLeft,
        ShiftRight,
        Less,
        LessEqual,
        Greater,
        GreaterEqual,
        Equal,
        NotEqual,
        BitAnd,
        BitXor,
        BitOr,
        LogicalAnd,
        LogicalOr,
        Call1,
        Call2,
    };

    struct Node
    {
        Op op = Op::Constant;
        double value = 0.0;    ///< Constant
        std::uint8_t func = 0; ///< Call1/Call2: function id
        std::int32_t lhs = -1; ///< operand node indices
        std::int32_t rhs = -1;
    };

private:
    [[nodiscard]] double Eval(std::int32_t node, double x) const noexcept;

    std::string m_text;
    std::vector<Node> m_nodes;
    std::int32_t m_root = -1;

    friend class FormulaParser;
};

} // namespace mdf::detail
