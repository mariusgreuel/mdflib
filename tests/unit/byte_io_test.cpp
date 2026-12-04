//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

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
    w.FixedString("##HD", 4);
    w.Zeros(4);
    w.U64(0x0102030405060708ULL);
    w.U16(0xBEEF);
    w.I8(-1);
    w.F64(2.0);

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
    w.FixedString("ab", 4);
    w.FixedString("abcdef", 3);
    ASSERT_EQ(buf.size(), 7U);
    EXPECT_EQ(buf[2], std::byte{0});
    EXPECT_EQ(buf[3], std::byte{0});
    EXPECT_EQ(buf[6], std::byte{'c'});
}

TEST(ByteWriter, AlignAndPatch)
{
    std::vector<std::byte> buf;
    ByteWriter w(buf);
    w.U8(1);
    w.Align(8);
    EXPECT_EQ(w.Size(), 8U);
    w.Align(8);
    EXPECT_EQ(w.Size(), 8U);

    const auto link_pos = w.Size();
    w.U64(0);
    w.Patch<std::uint64_t>(link_pos, 0x1234);
    EXPECT_EQ(LoadLe<std::uint64_t>(buf.data() + link_pos), 0x1234U);
}

TEST(ByteReader, ReadsWhatWriterWrote)
{
    std::vector<std::byte> buf;
    ByteWriter w(buf);
    w.FixedString("##CN", 4);
    w.U32(0);
    w.U64(160);
    w.I32(-42);
    w.F32(0.5F);
    w.F64(-3.25);

    ByteReader r(buf);
    EXPECT_EQ(r.Chars(4), "##CN");
    r.Skip(4);
    EXPECT_EQ(r.U64(), 160U);
    EXPECT_EQ(r.I32(), -42);
    EXPECT_EQ(r.F32(), 0.5F);
    EXPECT_EQ(r.F64(), -3.25);
    EXPECT_EQ(r.Remaining(), 0U);
}

TEST(ByteReader, TruncationThrowsWithAbsoluteOffset)
{
    const std::vector<std::byte> buf(6);
    ByteReader r(buf, 0x1000);
    (void)r.U32();
    try {
        (void)r.U32();
        FAIL() << "expected mdf::Error";
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), errc::FormatError);
        ASSERT_TRUE(e.FileOffset().has_value());
        EXPECT_EQ(*e.FileOffset(), 0x1004U);
    }
    EXPECT_EQ(r.Position(), 4U) << "position unchanged after failed read";
    EXPECT_THROW(r.Skip(3), Error);
    EXPECT_THROW(r.Seek(7), Error);
    EXPECT_NO_THROW(r.Seek(6));
    EXPECT_EQ(r.Bytes(0).size(), 0U);
}

} // namespace
} // namespace mdf::detail
