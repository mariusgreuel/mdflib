//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// Conversion semantics per ASAM MDF 4.3 section 6.17.

#include "detail/conv/converter.hpp"
#include "detail/diagnostics.hpp"
#include "support/recording_logger.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

namespace mdf::detail {
namespace {

using model::ConversionRef;
using model::Index;

constexpr double inf = std::numeric_limits<double>::infinity();

/// Builds a model with conversions; Add returns the index.
struct Model
{
    model::File file;

    Index Add(ConversionType type, std::vector<double> values = {}, std::vector<ConversionRef> refs = {},
              std::string name = {})
    {
        model::Conversion cc;
        cc.type = type;
        cc.values = std::move(values);
        cc.refs = std::move(refs);
        cc.name = std::move(name);
        file.conversions.push_back(std::move(cc));
        return static_cast<Index>(file.conversions.size() - 1);
    }

    Converter Make(Index index, bool integer = false) const { return Converter(file, index, integer, Diagnostics{}); }
};

std::string Text(const ConvertedValue& v)
{
    const auto* s = std::get_if<std::string>(&v);
    return s != nullptr ? *s : "<not a text>";
}

double Number(const ConvertedValue& v)
{
    const auto* d = std::get_if<double>(&v);
    return d != nullptr ? *d : std::numeric_limits<double>::quiet_NaN();
}

bool IsUndefined(const ConvertedValue& v)
{
    return std::holds_alternative<std::monostate>(v);
}

TEST(Converter, IdentityWithoutConversion)
{
    const Converter c;
    EXPECT_TRUE(c.IsIdentity());
    EXPECT_EQ(c.ToDouble(4.5), 4.5);
    EXPECT_EQ(Text(c.Convert(std::string_view("abc"))), "abc");
}

TEST(Converter, IdentityLinearRational)
{
    Model m;
    EXPECT_EQ(m.Make(m.Add(ConversionType::Identity)).ToDouble(7.0), 7.0);

    const auto lin = m.Make(m.Add(ConversionType::Linear, {10.0, 0.5})); // P1 + P2 * x
    EXPECT_EQ(lin.ToDouble(4.0), 12.0);
    EXPECT_TRUE(lin.IsNumeric());
    EXPECT_EQ(m.Make(m.Add(ConversionType::Linear, {3.0, 0.0})).ToDouble(99.0), 3.0) << "P2 = 0 maps to constant";

    // (P1 x^2 + P2 x + P3) / (P4 x^2 + P5 x + P6); spec example: x^2 + 1
    const auto rat = m.Make(m.Add(ConversionType::Rational, {1, 0, 1, 0, 0, 1}));
    EXPECT_EQ(rat.ToDouble(3.0), 10.0);
    const auto rat2 = m.Make(m.Add(ConversionType::Rational, {0, 2, 0, 0, 1, 1})); // 2x / (x + 1)
    EXPECT_EQ(rat2.ToDouble(3.0), 1.5);
}

TEST(Converter, MalformedParametersYieldUndefined)
{
    Model m;
    EXPECT_TRUE(IsUndefined(m.Make(m.Add(ConversionType::Linear, {1.0})).Convert(1.0)));
    EXPECT_TRUE(std::isnan(m.Make(m.Add(ConversionType::Rational, {1, 2})).ToDouble(1.0)));
    EXPECT_TRUE(IsUndefined(m.Make(m.Add(ConversionType::Table)).Convert(1.0)));
}

TEST(Converter, Algebraic)
{
    Model m;
    const auto c = m.Make(m.Add(ConversionType::Algebraic, {}, {std::string("X * X + 1")}));
    EXPECT_EQ(c.ToDouble(3.0), 10.0);

    test::RecordingLogger log;
    const auto bad_index = m.Add(ConversionType::Algebraic, {}, {std::string("X +")});
    const Converter bad(m.file, bad_index, false, Diagnostics(&log));
    EXPECT_TRUE(std::isnan(bad.ToDouble(1.0)));
    EXPECT_EQ(log.Count("invalid formula", Severity::Warning), 1U);
}

TEST(Converter, TableWithInterpolation)
{
    Model m; // keys 0, 10, 20 -> values 100, 200, 0
    const auto c = m.Make(m.Add(ConversionType::TableInterpolated, {0, 100, 10, 200, 20, 0}));
    EXPECT_EQ(c.ToDouble(-5.0), 100.0) << "below first key";
    EXPECT_EQ(c.ToDouble(0.0), 100.0);
    EXPECT_EQ(c.ToDouble(5.0), 150.0);
    EXPECT_EQ(c.ToDouble(10.0), 200.0);
    EXPECT_EQ(c.ToDouble(15.0), 100.0);
    EXPECT_EQ(c.ToDouble(20.0), 0.0);
    EXPECT_EQ(c.ToDouble(99.0), 0.0) << "above last key";
}

TEST(Converter, TableWithoutInterpolationUsesNearestKey)
{
    Model m; // keys 0, 10 -> values 1, 2
    const auto c = m.Make(m.Add(ConversionType::Table, {0, 1, 10, 2}));
    EXPECT_EQ(c.ToDouble(-1.0), 1.0);
    EXPECT_EQ(c.ToDouble(4.9), 1.0);
    EXPECT_EQ(c.ToDouble(5.0), 1.0) << "exactly between: lower key";
    EXPECT_EQ(c.ToDouble(5.1), 2.0);
    EXPECT_EQ(c.ToDouble(10.0), 2.0);
    EXPECT_EQ(c.ToDouble(11.0), 2.0);
}

TEST(Converter, ValueRangeToValue)
{
    Model m; // [0,10] -> 1, [10,20] -> 2 (float: [0,10), [10,20)), default -1
    const auto index = m.Add(ConversionType::ValueRangeToValue, {0, 10, 1, 10, 20, 2, -1});
    const auto as_int = m.Make(index, true);
    const auto as_float = m.Make(index, false);
    EXPECT_EQ(as_int.ToDouble(10.0), 1.0) << "integer: upper bound inclusive, first range wins";
    EXPECT_EQ(as_float.ToDouble(10.0), 2.0) << "float: upper bound exclusive";
    EXPECT_EQ(as_float.ToDouble(9.99), 1.0);
    EXPECT_EQ(as_int.ToDouble(20.0), 2.0);
    EXPECT_EQ(as_float.ToDouble(20.0), -1.0);
    EXPECT_EQ(as_int.ToDouble(-1.0), -1.0) << "default";

    const auto open = m.Make(m.Add(ConversionType::ValueRangeToValue, {-inf, 0, -1, 0, inf, 1, 0}));
    EXPECT_EQ(open.ToDouble(-1e300), -1.0);
    EXPECT_EQ(open.ToDouble(1e300), 1.0);
}

TEST(Converter, ValueToTextWithScaleConversionAndNil)
{
    Model m;
    const auto scale = m.Add(ConversionType::Linear, {0, 10});
    // keys 0, 1, 2 -> "Off", "On", NIL; default -> scale conversion
    const auto c = m.Make(m.Add(ConversionType::ValueToText, {0, 1, 2},
                                {std::string("Off"), std::string("On"), std::monostate{}, scale}));
    EXPECT_FALSE(c.IsNumeric());
    EXPECT_EQ(Text(c.Convert(0.0)), "Off");
    EXPECT_EQ(Text(c.Convert(1.0)), "On");
    EXPECT_TRUE(IsUndefined(c.Convert(2.0))) << "NIL link: undefined, not 1:1";
    EXPECT_EQ(Number(c.Convert(5.0)), 50.0) << "default scale conversion";
    EXPECT_EQ(c.ToDouble(5.0), 50.0);
    EXPECT_TRUE(std::isnan(c.ToDouble(1.0))) << "text result as number";

    const auto no_default = m.Make(m.Add(ConversionType::ValueToText, {0}, {std::string("zero"), std::monostate{}}));
    EXPECT_TRUE(IsUndefined(no_default.Convert(1.0)));
}

TEST(Converter, RangeToText)
{
    Model m; // [0,10] low, [10,20] high, default "?"
    const auto index = m.Add(ConversionType::RangeToText, {0, 10, 10, 20},
                             {std::string("low"), std::string("high"), std::string("?")});
    EXPECT_EQ(Text(m.Make(index, true).Convert(10.0)), "low");
    EXPECT_EQ(Text(m.Make(index, false).Convert(10.0)), "high");
    EXPECT_EQ(Text(m.Make(index, false).Convert(25.0)), "?");
}

TEST(Converter, TextToValue)
{
    Model m;
    const auto c = m.Make(m.Add(ConversionType::TextToValue, {1, 2, -1}, {std::string("one"), std::string("two")}));
    EXPECT_EQ(Number(c.Convert(std::string_view("two"))), 2.0);
    EXPECT_EQ(Number(c.Convert(std::string_view("Two"))), -1.0) << "case sensitive, default";
    EXPECT_EQ(Number(c.Convert(7.0)), 7.0) << "numeric input unchanged";
}

TEST(Converter, TextToText)
{
    Model m; // "a" -> "A", "b" -> NIL (unchanged), default NIL
    const auto keep =
        m.Make(m.Add(ConversionType::TextToText, {},
                     {std::string("a"), std::string("A"), std::string("b"), std::monostate{}, std::monostate{}}));
    EXPECT_EQ(Text(keep.Convert(std::string_view("a"))), "A");
    EXPECT_EQ(Text(keep.Convert(std::string_view("b"))), "b");
    EXPECT_EQ(Text(keep.Convert(std::string_view("z"))), "z");

    const auto with_default =
        m.Make(m.Add(ConversionType::TextToText, {}, {std::string("a"), std::string("A"), std::string("other")}));
    EXPECT_EQ(Text(with_default.Convert(std::string_view("z"))), "other");
}

TEST(Converter, BitfieldText)
{
    Model m;
    const auto gear =
        m.Add(ConversionType::ValueToText, {0, 1}, {std::string("P"), std::string("D"), std::monostate{}}, "Gear");
    const auto flags = m.Add(ConversionType::ValueToText, {0x10}, {std::string("Error"), std::monostate{}});
    auto& cc = m.file.conversions[m.Add(ConversionType::BitfieldText, {}, {gear, flags})];
    cc.masks = {0x0F, 0x10};
    const auto c = m.Make(static_cast<Index>(m.file.conversions.size() - 1), true);

    EXPECT_EQ(Text(c.Convert(0x11)), "Gear = D|Error");
    EXPECT_EQ(Text(c.Convert(0x00)), "Gear = P") << "masked 0 -> undefined -> ignored for second entry";
    EXPECT_EQ(Text(c.Convert(0x12)), "Error") << "gear 2 is undefined";
}

TEST(Converter, CyclicScaleConversionTerminates)
{
    Model m;
    const auto a = m.Add(ConversionType::ValueToText, {}, {std::monostate{}});
    m.file.conversions[a].refs[0] = a; // default link points to itself
    const auto c = m.Make(a);
    EXPECT_TRUE(IsUndefined(c.Convert(1.0)));
}

} // namespace
} // namespace mdf::detail
