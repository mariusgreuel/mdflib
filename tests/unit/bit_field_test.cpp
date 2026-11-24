#include "detail/data/bit_field.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <random>
#include <vector>

namespace mdf::detail {
namespace {

std::vector<std::byte> make_record(std::initializer_list<unsigned> values)
{
    std::vector<std::byte> r;
    for (const unsigned v : values) {
        r.push_back(static_cast<std::byte>(v));
    }
    return r;
}

// Reference implementation, written bit by bit directly from the spec text:
// copy the signal bytes (reversed for big-endian) into a little-endian buffer,
// then pick bits [bit_offset, bit_offset + bit_count).
std::uint64_t reference_read(const std::vector<std::byte>& record, const BitLayout& l)
{
    const unsigned n = l.byte_count();
    std::vector<std::uint8_t> buffer(n);
    for (unsigned i = 0; i < n; ++i) {
        const auto b = static_cast<std::uint8_t>(record[l.byte_offset + i]);
        buffer[l.byte_order == std::endian::little ? i : n - 1U - i] = b;
    }
    std::uint64_t value = 0;
    for (unsigned bit = 0; bit < l.bit_count; ++bit) {
        const unsigned pos = l.bit_offset + bit;
        const unsigned set = (static_cast<unsigned>(buffer[pos / 8U]) >> (pos % 8U)) & 1U;
        value |= static_cast<std::uint64_t>(set) << bit;
    }
    return value;
}

TEST(BitField, SpecExampleLittleEndian)
{
    // ASAM MDF 4.3, Figure 45. Record ID byte is skipped, i.e. data starts at 0x23.
    const auto record = make_record({0x23, 0x45, 0xAB, 0xCD, 0xEF});
    const BitLayout layout{2, 6, 14, std::endian::little};
    EXPECT_EQ(layout.byte_count(), 3U);
    EXPECT_EQ(read_bits(record.data(), layout), 16182U);
}

TEST(BitField, SpecExampleBigEndian)
{
    // ASAM MDF 4.3, Figure 46.
    const auto record = make_record({0x23, 0x45, 0xAB, 0xCD, 0xEF});
    const BitLayout layout{2, 6, 14, std::endian::big};
    EXPECT_EQ(read_bits(record.data(), layout), 12087U);
}

TEST(BitField, ByteAlignedValues)
{
    const auto record = make_record({0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08});
    EXPECT_EQ(read_bits(record.data(), {0, 0, 8, std::endian::little}), 0x01U);
    EXPECT_EQ(read_bits(record.data(), {1, 0, 16, std::endian::little}), 0x0302U);
    EXPECT_EQ(read_bits(record.data(), {1, 0, 16, std::endian::big}), 0x0203U);
    EXPECT_EQ(read_bits(record.data(), {0, 0, 32, std::endian::big}), 0x01020304U);
    EXPECT_EQ(read_bits(record.data(), {0, 0, 64, std::endian::little}), 0x0807060504030201ULL);
    EXPECT_EQ(read_bits(record.data(), {0, 0, 64, std::endian::big}), 0x0102030405060708ULL);
}

TEST(BitField, SingleBits)
{
    const auto record = make_record({0b1010'0101});
    for (std::uint8_t bit = 0; bit < 8; ++bit) {
        EXPECT_EQ(read_bits(record.data(), {0, bit, 1, std::endian::little}), (0b1010'0101U >> bit) & 1U);
        EXPECT_EQ(read_bits(record.data(), {0, bit, 1, std::endian::big}), (0b1010'0101U >> bit) & 1U);
    }
}

TEST(BitField, SixtyFourBitsSpanningNineBytes)
{
    auto record = make_record({0x80, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F});
    const BitLayout le{0, 7, 64, std::endian::little};
    ASSERT_EQ(le.byte_count(), 9U);
    EXPECT_EQ(read_bits(record.data(), le), ~std::uint64_t{0});
    EXPECT_EQ(read_bits(record.data(), le), reference_read(record, le));

    const BitLayout be{0, 7, 64, std::endian::big};
    EXPECT_EQ(read_bits(record.data(), be), reference_read(record, be));
}

TEST(BitField, SignExtension)
{
    EXPECT_EQ(sign_extend(0x1FFFU, 13), -1);
    EXPECT_EQ(sign_extend(0x1000U, 13), -4096);
    EXPECT_EQ(sign_extend(0x0FFFU, 13), 4095);
    EXPECT_EQ(sign_extend(1U, 1), -1);
    EXPECT_EQ(sign_extend(0x8000000000000000ULL, 64), INT64_MIN);

    const auto record = make_record({0xF0, 0xFF});
    EXPECT_EQ(read_signed_bits(record.data(), {0, 4, 12, std::endian::little}), -1);
}

TEST(BitField, FromBitPosition)
{
    constexpr auto l = BitLayout::from_bit_position(21, 10, std::endian::little);
    static_assert(l.byte_offset == 2 && l.bit_offset == 5 && l.bit_count == 10);
    static_assert(l.byte_count() == 2 && l.end_byte() == 4);
}

// Exhaustive over all offsets/widths/orders, random values: read must match the
// reference, write must round-trip and leave all surrounding bits untouched.
TEST(BitField, ExhaustiveAgainstReference)
{
    std::mt19937_64 rng(0x5EED);
    constexpr std::uint32_t byte_offset = 3;
    for (const auto order : {std::endian::little, std::endian::big}) {
        for (std::uint8_t bit_offset = 0; bit_offset < 8; ++bit_offset) {
            for (unsigned bit_count = 1; bit_count <= 64; ++bit_count) {
                const BitLayout layout{byte_offset, bit_offset, static_cast<std::uint8_t>(bit_count), order};
                for (int iteration = 0; iteration < 8; ++iteration) {
                    std::vector<std::byte> record(16);
                    for (auto& b : record) {
                        b = static_cast<std::byte>(rng());
                    }
                    ASSERT_EQ(read_bits(record.data(), layout), reference_read(record, layout))
                        << "order=" << (order == std::endian::little ? "LE" : "BE")
                        << " bit_offset=" << int{bit_offset} << " bit_count=" << bit_count;

                    const auto before = record;
                    const std::uint64_t value = rng();
                    write_bits(record.data(), layout, value);

                    const std::uint64_t mask = bit_count == 64 ? ~0ULL : (1ULL << bit_count) - 1ULL;
                    ASSERT_EQ(read_bits(record.data(), layout), value & mask);

                    // Restore the field to its old value: the record must equal `before`.
                    write_bits(record.data(), layout, reference_read(before, layout));
                    ASSERT_EQ(record, before) << "neighbouring bits modified";
                }
            }
        }
    }
}

} // namespace
} // namespace mdf::detail
