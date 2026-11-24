#include "detail/util/endian.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <limits>

namespace mdf::detail {
namespace {

static_assert(byteswap(std::uint16_t{0x1234}) == 0x3412);
static_assert(byteswap(std::uint32_t{0x12345678}) == 0x78563412U);
static_assert(byteswap(std::uint64_t{0x0102030405060708}) == 0x0807060504030201ULL);
static_assert(byteswap(std::uint8_t{0xAB}) == 0xAB);
static_assert(byteswap(std::int16_t{0x0080}) == std::int16_t{-32768});

template <typename T, std::size_t N>
std::array<std::byte, N> bytes_of(const std::array<unsigned, N>& values)
{
    std::array<std::byte, N> result{};
    for (std::size_t i = 0; i < N; ++i) {
        result[i] = static_cast<std::byte>(values[i]);
    }
    return result;
}

TEST(Endian, RuntimeByteswapMatchesConstexpr)
{
    volatile std::uint32_t v = 0xA1B2C3D4U;
    EXPECT_EQ(byteswap(static_cast<std::uint32_t>(v)), 0xD4C3B2A1U);
    volatile std::uint64_t w = 0x1122334455667788ULL;
    EXPECT_EQ(byteswap(static_cast<std::uint64_t>(w)), 0x8877665544332211ULL);
    volatile std::uint16_t s = 0xBEEF;
    EXPECT_EQ(byteswap(static_cast<std::uint16_t>(s)), 0xEFBE);
}

TEST(Endian, LoadLittleAndBigEndianIntegers)
{
    const auto b = bytes_of<std::uint8_t, 8>({0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08});
    EXPECT_EQ(load_le<std::uint16_t>(b.data()), 0x0201);
    EXPECT_EQ(load_be<std::uint16_t>(b.data()), 0x0102);
    EXPECT_EQ(load_le<std::uint32_t>(b.data()), 0x04030201U);
    EXPECT_EQ(load_be<std::uint32_t>(b.data()), 0x01020304U);
    EXPECT_EQ(load_le<std::uint64_t>(b.data()), 0x0807060504030201ULL);
    EXPECT_EQ(load_be<std::uint64_t>(b.data()), 0x0102030405060708ULL);
    EXPECT_EQ(load_le<std::uint32_t>(b.data() + 1), 0x05040302U) << "unaligned load";
}

TEST(Endian, LoadSignedIntegers)
{
    const auto b = bytes_of<std::uint8_t, 4>({0xFE, 0xFF, 0xFF, 0xFF});
    EXPECT_EQ(load_le<std::int32_t>(b.data()), -2);
    EXPECT_EQ(load_le<std::int16_t>(b.data()), -2);
    EXPECT_EQ(load_be<std::int16_t>(b.data()), static_cast<std::int16_t>(0xFEFF));
}

TEST(Endian, LoadFloatingPoint)
{
    // 1.5 = 0x3FF8000000000000 (double), 0x3FC00000 (float)
    const auto d = bytes_of<std::uint8_t, 8>({0, 0, 0, 0, 0, 0, 0xF8, 0x3F});
    EXPECT_EQ(load_le<double>(d.data()), 1.5);
    const auto f = bytes_of<std::uint8_t, 4>({0x3F, 0xC0, 0x00, 0x00});
    EXPECT_EQ(load_be<float>(f.data()), 1.5F);
}

TEST(Endian, StoreRoundTrip)
{
    std::array<std::byte, 8> buf{};

    store_le<std::uint32_t>(buf.data(), 0x11223344U);
    EXPECT_EQ(buf[0], std::byte{0x44});
    EXPECT_EQ(buf[3], std::byte{0x11});

    store_be<std::uint32_t>(buf.data(), 0x11223344U);
    EXPECT_EQ(buf[0], std::byte{0x11});
    EXPECT_EQ(buf[3], std::byte{0x44});

    store_be<double>(buf.data(), -0.25);
    EXPECT_EQ(load_be<double>(buf.data()), -0.25);
    store_le<std::int64_t>(buf.data(), std::numeric_limits<std::int64_t>::min());
    EXPECT_EQ(load_le<std::int64_t>(buf.data()), std::numeric_limits<std::int64_t>::min());
}

} // namespace
} // namespace mdf::detail
