//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <gtest/gtest.h>

#include <bit>
#include <cstdint>
#include <cstring>

namespace {

TEST(Platform, ByteOrderIsKnown)
{
    static_assert(std::endian::native == std::endian::little || std::endian::native == std::endian::big,
                  "mixed-endian platforms are not supported");
}

TEST(Platform, ByteOrderMatchesExpectation)
{
    const std::uint32_t value = 0x01020304U;
    unsigned char bytes[sizeof(value)];
    std::memcpy(bytes, &value, sizeof(value));

#if defined(MDF_TEST_EXPECT_BIG_ENDIAN)
    EXPECT_EQ(std::endian::native, std::endian::big);
    EXPECT_EQ(bytes[0], 0x01);
#else
    EXPECT_EQ(std::endian::native, std::endian::little);
    EXPECT_EQ(bytes[0], 0x04);
#endif
}

} // namespace
