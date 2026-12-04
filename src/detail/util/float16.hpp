//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// IEEE 754 binary16 (half precision) conversion, used for MDF 4.2+ float
// channels with cn_bit_count == 16.

#include <bit>
#include <cstdint>

namespace mdf::detail {

[[nodiscard]] constexpr double HalfToDouble(std::uint16_t h) noexcept
{
    const std::uint64_t sign = static_cast<std::uint64_t>(h & 0x8000U) << 48U;
    const unsigned exp = (h >> 10U) & 0x1FU;
    std::uint64_t mant = h & 0x3FFU;

    std::uint64_t bits = 0;
    if (exp == 0x1FU) { // Inf / NaN (payload preserved, shifted into place)
        bits = sign | 0x7FF0000000000000ULL | (mant << 42U);
    } else if (exp != 0) { // normal
        bits = sign | (static_cast<std::uint64_t>(exp - 15U + 1023U) << 52U) | (mant << 42U);
    } else if (mant == 0) { // +-0
        bits = sign;
    } else { // subnormal: normalise
        int e = -14;
        while ((mant & 0x400U) == 0) {
            mant <<= 1U;
            --e;
        }
        mant &= 0x3FFU;
        bits = sign | (static_cast<std::uint64_t>(e + 1023) << 52U) | (mant << 42U);
    }
    return std::bit_cast<double>(bits);
}

/// Converts with round-to-nearest-even; overflow yields +-Inf.
[[nodiscard]] constexpr std::uint16_t DoubleToHalf(double value) noexcept
{
    const auto bits = std::bit_cast<std::uint64_t>(value);
    const auto sign = static_cast<std::uint16_t>((bits >> 48U) & 0x8000U);
    const int exp = static_cast<int>((bits >> 52U) & 0x7FFU);
    const std::uint64_t mant = bits & 0xFFFFFFFFFFFFFULL;

    if (exp == 0x7FF) { // Inf / NaN (keep NaN quiet and non-zero)
        if (mant == 0) {
            return static_cast<std::uint16_t>(sign | 0x7C00U);
        }
        return static_cast<std::uint16_t>(sign | 0x7E00U | (mant >> 42U));
    }

    const int e = exp - 1023 + 15;
    if (e >= 31) {
        return static_cast<std::uint16_t>(sign | 0x7C00U);
    }

    if (e <= 0) { // half subnormal (or zero)
        if (exp == 0) {
            return sign; // double zero/subnormal is far below half range
        }
        const std::uint64_t m = mant | (1ULL << 52U);
        const auto shift = static_cast<unsigned>(43 - e); // >= 43
        if (shift > 63U) {
            return sign;
        }
        std::uint64_t h = m >> shift;
        const std::uint64_t rem = m & ((1ULL << shift) - 1U);
        const std::uint64_t halfway = 1ULL << (shift - 1U);
        if (rem > halfway || (rem == halfway && (h & 1U) != 0)) {
            ++h; // may carry into the smallest normal, which is correct
        }
        return static_cast<std::uint16_t>(sign | h);
    }

    std::uint32_t h = (static_cast<std::uint32_t>(e) << 10U) | static_cast<std::uint32_t>(mant >> 42U);
    const std::uint64_t rem = mant & ((1ULL << 42U) - 1U);
    constexpr std::uint64_t halfway = 1ULL << 41U;
    if (rem > halfway || (rem == halfway && (h & 1U) != 0)) {
        ++h; // may carry into the exponent, up to Inf, which is correct
    }
    return static_cast<std::uint16_t>(sign | h);
}

} // namespace mdf::detail
