#include "detail/util/byte_reader.hpp"
#include "detail/util/byte_writer.hpp"

#include <gtest/gtest.h>

#include <vector>

namespace mdf::detail {
namespace {

TEST(ByteWriter, WritesLittleEndianFields)
{
    std::vector<std::byte> buf;
    ByteWriter w(buf);
    w.fixed_string("##HD", 4);
    w.zeros(4);
    w.u64(0x0102030405060708ULL);
    w.u16(0xBEEF);
    w.i8(-1);
    w.f64(2.0);

    ASSERT_EQ(buf.size(), 4U + 4U + 8U + 2U + 1U + 8U);
    EXPECT_EQ(buf[0], std::byte{'#'});
    EXPECT_EQ(buf[3], std::byte{'D'});
    EXPECT_EQ(buf[8], std::byte{0x08});
    EXPECT_EQ(buf[15], std::byte{0x01});
    EXPECT_EQ(buf[16], std::byte{0xEF});
    EXPECT_EQ(buf[18], std::byte{0xFF});
}

TEST(ByteWriter, FixedStringPadsAndTruncates)
{
    std::vector<std::byte> buf;
    ByteWriter w(buf);
    w.fixed_string("ab", 4);
    w.fixed_string("abcdef", 3);
    ASSERT_EQ(buf.size(), 7U);
    EXPECT_EQ(buf[2], std::byte{0});
    EXPECT_EQ(buf[3], std::byte{0});
    EXPECT_EQ(buf[6], std::byte{'c'});
}

TEST(ByteWriter, AlignAndPatch)
{
    std::vector<std::byte> buf;
    ByteWriter w(buf);
    w.u8(1);
    w.align(8);
    EXPECT_EQ(w.size(), 8U);
    w.align(8);
    EXPECT_EQ(w.size(), 8U);

    const auto link_pos = w.size();
    w.u64(0);
    w.patch<std::uint64_t>(link_pos, 0x1234);
    EXPECT_EQ(load_le<std::uint64_t>(buf.data() + link_pos), 0x1234U);
}

TEST(ByteReader, ReadsWhatWriterWrote)
{
    std::vector<std::byte> buf;
    ByteWriter w(buf);
    w.fixed_string("##CN", 4);
    w.u32(0);
    w.u64(160);
    w.i32(-42);
    w.f32(0.5F);
    w.f64(-3.25);

    ByteReader r(buf);
    EXPECT_EQ(r.chars(4), "##CN");
    r.skip(4);
    EXPECT_EQ(r.u64(), 160U);
    EXPECT_EQ(r.i32(), -42);
    EXPECT_EQ(r.f32(), 0.5F);
    EXPECT_EQ(r.f64(), -3.25);
    EXPECT_EQ(r.remaining(), 0U);
}

TEST(ByteReader, TruncationThrowsWithAbsoluteOffset)
{
    const std::vector<std::byte> buf(6);
    ByteReader r(buf, 0x1000);
    (void)r.u32();
    try {
        (void)r.u32();
        FAIL() << "expected mdf::Error";
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), errc::format_error);
        ASSERT_TRUE(e.file_offset().has_value());
        EXPECT_EQ(*e.file_offset(), 0x1004U);
    }
    EXPECT_EQ(r.position(), 4U) << "position unchanged after failed read";
    EXPECT_THROW(r.skip(3), Error);
    EXPECT_THROW(r.seek(7), Error);
    EXPECT_NO_THROW(r.seek(6));
    EXPECT_EQ(r.bytes(0).size(), 0U);
}

} // namespace
} // namespace mdf::detail
