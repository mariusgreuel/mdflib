//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <mdf/error.hpp>

#include "detail/conv/formula.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

namespace mdf::detail {
namespace {

double Eval(std::string_view text, double x = 0.0)
{
    return Formula::Parse(text).Evaluate(x);
}

TEST(Formula, SpecExample)
{
    // ASAM MDF 4.3, 6.17.5: "X * X + 1"
    EXPECT_EQ(Eval("X * X + 1", 3.0), 10.0);
}

TEST(Formula, ArithmeticAndPrecedence)
{
    EXPECT_EQ(Eval("1 + 2 * 3"), 7.0);
    EXPECT_EQ(Eval("(1 + 2) * 3"), 9.0);
    EXPECT_EQ(Eval("10 - 4 - 3"), 3.0) << "left associative";
    EXPECT_EQ(Eval("100 / 10 / 5"), 2.0);
    EXPECT_EQ(Eval("7 % 4"), 3.0);
    EXPECT_EQ(Eval("-x + 5", 2.0), 3.0);
    EXPECT_EQ(Eval("- -x", 2.0), 2.0);
    EXPECT_EQ(Eval("+x", 2.0), 2.0);
    EXPECT_EQ(Eval("2 * -3"), -6.0);
    EXPECT_DOUBLE_EQ(Eval("1.5e2 + .5"), 150.5);
    EXPECT_EQ(Eval("0x10 + 0XfF"), 271.0);
}

TEST(Formula, VariableSpellings)
{
    for (const auto* name : {"X", "x", "X1", "x1"}) {
        EXPECT_EQ(Eval(std::string(name) + " * 2", 21.0), 42.0) << name;
    }
}

TEST(Formula, ComparisonAndLogic)
{
    EXPECT_EQ(Eval("x > 3", 4.0), 1.0);
    EXPECT_EQ(Eval("x >= 4", 4.0), 1.0);
    EXPECT_EQ(Eval("x < 4", 4.0), 0.0);
    EXPECT_EQ(Eval("x <= 4", 4.0), 1.0);
    EXPECT_EQ(Eval("x == 4", 4.0), 1.0);
    EXPECT_EQ(Eval("x != 4", 4.0), 0.0);
    EXPECT_EQ(Eval("!x", 0.0), 1.0);
    EXPECT_EQ(Eval("!(x != 0)", 3.0), 0.0);
    EXPECT_EQ(Eval("x > 1 && x < 5", 3.0), 1.0);
    EXPECT_EQ(Eval("x < 1 || x > 5", 3.0), 0.0);
    EXPECT_EQ(Eval("1 + 1 == 2"), 1.0) << "arithmetic binds tighter than comparison";
}

TEST(Formula, BitwiseOperators)
{
    EXPECT_EQ(Eval("x & 0x0F", 0xAB), 0x0B);
    EXPECT_EQ(Eval("x | 0x0F", 0xA0), 0xAF);
    EXPECT_EQ(Eval("x ^ 0xFF", 0x0F), 0xF0);
    EXPECT_EQ(Eval("~x", 0.0), -1.0);
    EXPECT_EQ(Eval("1 << 10"), 1024.0);
    EXPECT_EQ(Eval("x >> 4", 0xF0), 0x0F);
    EXPECT_EQ(Eval("-16 >> 2"), -4.0) << "arithmetic shift";
    EXPECT_EQ(Eval("x >> 8 & 0xFF", 0x1234), 0x12) << "shift binds tighter than &";
}

TEST(Formula, Functions)
{
    EXPECT_EQ(Eval("abs(x)", -2.5), 2.5);
    EXPECT_EQ(Eval("sqrt(x)", 16.0), 4.0);
    EXPECT_DOUBLE_EQ(Eval("exp(1)"), std::numbers::e);
    EXPECT_DOUBLE_EQ(Eval("ln(x)", std::numbers::e), 1.0);
    EXPECT_DOUBLE_EQ(Eval("log(1000)"), 3.0);
    EXPECT_DOUBLE_EQ(Eval("log10(100)"), 2.0);
    EXPECT_DOUBLE_EQ(Eval("sin(x)", std::numbers::pi / 2), 1.0);
    EXPECT_DOUBLE_EQ(Eval("cos(0) + tan(0) + asin(0) + acos(1) + atan(0)"), 1.0);
    EXPECT_DOUBLE_EQ(Eval("sinh(0) + cosh(0) + tanh(0)"), 1.0);
    EXPECT_EQ(Eval("pow(2, 10)"), 1024.0);
    EXPECT_DOUBLE_EQ(Eval("atan2(1, 1)"), std::numbers::pi / 4);
    EXPECT_EQ(Eval("floor(2.7) + ceil(2.2)"), 5.0);
    EXPECT_EQ(Eval("min(x, 3) + max(x, 3)", 5.0), 8.0);
    EXPECT_EQ(Eval(" pow ( x , 2 ) ", 3.0), 9.0) << "whitespace";
}

TEST(Formula, DomainErrorsYieldNanOrInf)
{
    EXPECT_TRUE(std::isinf(Eval("1 / x", 0.0)));
    EXPECT_TRUE(std::isnan(Eval("sqrt(x)", -1.0)));
    EXPECT_TRUE(std::isnan(Eval("ln(x)", -1.0)));
}

TEST(Formula, SyntaxErrors)
{
    for (const auto* text :
         {"", "x +", "(x", "x)", "foo(x)", "pow(x)", "sin(x, 1)", "x = 1", "1 2", "y", "x $ 2", "0x", "3 +* 4"}) {
        try {
            (void)Formula::Parse(text);
            ADD_FAILURE() << "accepted: " << text;
        } catch (const Error& e) {
            EXPECT_EQ(e.code(), errc::FormatError) << text;
            EXPECT_NE(std::string(e.what()).find("invalid formula"), std::string::npos);
        }
    }
}

TEST(Formula, DeepNestingIsRejectedNotCrashing)
{
    const std::string deep = std::string(100000, '(') + "x" + std::string(100000, ')');
    EXPECT_THROW((void)Formula::Parse(deep), Error);
}

} // namespace
} // namespace mdf::detail
