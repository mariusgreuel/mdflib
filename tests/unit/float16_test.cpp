//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/util/float16.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <limits>

namespace mdf::detail {
namespace {

static_assert(HalfToDouble(0x3C00) == 1.0);
static_assert(DoubleToHalf(1.0) == 0x3C00);

TEST(Float16, KnownValues)
{
    EXPECT_EQ(HalfToDouble(0x0000), 0.0);
    EXPECT_TRUE(std::signbit(HalfToDouble(0x8000)));
    EXPECT_EQ(HalfToDouble(0xC000), -2.0);
    EXPECT_EQ(HalfToDouble(0x7BFF), 65504.0);
    EXPECT_EQ(HalfToDouble(0x0400), std::ldexp(1.0, -14)); // smallest normal
    EXPECT_EQ(HalfToDouble(0x0001), std::ldexp(1.0, -24)); // smallest subnormal
    EXPECT_EQ(HalfToDouble(0x03FF), std::ldexp(1023.0, -24));
    EXPECT_EQ(HalfToDouble(0x3555), 0.333251953125);
    EXPECT_EQ(HalfToDouble(0x7C00), std::numeric_limits<double>::infinity());
    EXPECT_EQ(HalfToDouble(0xFC00), -std::numeric_limits<double>::infinity());
    EXPECT_TRUE(std::isnan(HalfToDouble(0x7E00)));
}

TEST(Float16, EncodeKnownValues)
{
    EXPECT_EQ(DoubleToHalf(0.0), 0x0000);
    EXPECT_EQ(DoubleToHalf(-0.0), 0x8000);
    EXPECT_EQ(DoubleToHalf(-2.0), 0xC000);
    EXPECT_EQ(DoubleToHalf(65504.0), 0x7BFF);
    EXPECT_EQ(DoubleToHalf(1e6), 0x7C00);
    EXPECT_EQ(DoubleToHalf(-1e6), 0xFC00);
    EXPECT_EQ(DoubleToHalf(std::numeric_limits<double>::infinity()), 0x7C00);
    EXPECT_EQ(DoubleToHalf(std::ldexp(1.0, -24)), 0x0001);
    EXPECT_EQ(DoubleToHalf(std::ldexp(1.0, -26)), 0x0000) << "below half of smallest subnormal";
    EXPECT_EQ(DoubleToHalf(1e-300), 0x0000);
    EXPECT_EQ(DoubleToHalf(std::numeric_limits<double>::denorm_min()), 0x0000);
    EXPECT_EQ(DoubleToHalf(std::nan("")) & 0x7C00, 0x7C00);
    EXPECT_NE(DoubleToHalf(std::nan("")) & 0x03FF, 0);
}

TEST(Float16, RoundsToNearestEven)
{
    // Spacing at 2048 is 2: 2049 is a tie -> 2048 (even), 2051 tie -> 2052.
    EXPECT_EQ(HalfToDouble(DoubleToHalf(2049.0)), 2048.0);
    EXPECT_EQ(HalfToDouble(DoubleToHalf(2051.0)), 2052.0);
    EXPECT_EQ(HalfToDouble(DoubleToHalf(2049.5)), 2050.0);
    // 65520 is the tie between 65504 and overflow -> rounds to Inf (even).
    EXPECT_EQ(DoubleToHalf(65519.0), 0x7BFF);
    EXPECT_EQ(DoubleToHalf(65520.0), 0x7C00);
    // Tie between 0 and the smallest subnormal rounds to 0 (even).
    EXPECT_EQ(DoubleToHalf(std::ldexp(1.0, -25)), 0x0000);
    EXPECT_EQ(DoubleToHalf(std::ldexp(1.5, -25)), 0x0001);
    // Largest subnormal + rounding carries into the smallest normal.
    EXPECT_EQ(DoubleToHalf(std::ldexp(1023.75, -24)), 0x0400);
}

TEST(Float16, AllFiniteValuesRoundTrip)
{
    for (std::uint32_t h = 0; h <= 0xFFFFU; ++h) {
        const auto half = static_cast<std::uint16_t>(h);
        const double d = HalfToDouble(half);
        if (std::isnan(d)) {
            EXPECT_TRUE(std::isnan(HalfToDouble(DoubleToHalf(d)))) << std::hex << h;
            continue;
        }
        EXPECT_EQ(DoubleToHalf(d), half) << std::hex << h;
    }
}

} // namespace
} // namespace mdf::detail
