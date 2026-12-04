//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/util/text.hpp"

#include <gtest/gtest.h>

#include <vector>

namespace mdf::detail {
namespace {

std::vector<std::byte> Bytes(std::initializer_list<unsigned> values)
{
    std::vector<std::byte> b;
    for (const auto v : values) {
        b.push_back(static_cast<std::byte>(v));
    }
    return b;
}

TEST(Text, Latin1ToUtf8)
{
    EXPECT_EQ(DecodeText(Bytes({'A', 0xE4, 0xDF, 0}), TextEncoding::Latin1), "A\xC3\xA4\xC3\x9F");
}

TEST(Text, Windows1252RoundTrip)
{
    // 0x80 = euro sign, 0x9F = Y with diaeresis, 0x81 is undefined (kept as U+0081).
    const auto cp = Bytes({'a', 0x80, 0x9F, 0x81, 0xE9});
    const std::string utf8 = DecodeText(cp, TextEncoding::Windows1252);
    EXPECT_EQ(utf8, "a\xE2\x82\xAC\xC5\xB8\xC2\x81\xC3\xA9");
    EXPECT_EQ(EncodeText(utf8, TextEncoding::Windows1252), cp);
    // Every byte round-trips.
    for (unsigned c = 1; c < 256; ++c) {
        const auto b = Bytes({c});
        EXPECT_EQ(EncodeText(DecodeText(b, TextEncoding::Windows1252), TextEncoding::Windows1252), b) << c;
    }
    EXPECT_EQ(EncodeText("\xE4\xB8\xAD", TextEncoding::Windows1252), Bytes({'?'})); // not representable
}

TEST(Text, Utf8IsTrimmedAtNulAndBomRemoved)
{
    EXPECT_EQ(DecodeText(Bytes({'a', 'b', 0, 'c'}), TextEncoding::Utf8), "ab");
    EXPECT_EQ(DecodeText(Bytes({0xEF, 0xBB, 0xBF, 'x'}), TextEncoding::Utf8), "x");
    EXPECT_EQ(DecodeText(Bytes({0xE2, 0x82, 0xAC}), TextEncoding::Utf8), "\xE2\x82\xAC");
    EXPECT_EQ(DecodeText({}, TextEncoding::Utf8), "");
}

TEST(Text, Utf16BothByteOrders)
{
    // "A€" + NUL + "B"
    EXPECT_EQ(DecodeText(Bytes({'A', 0, 0xAC, 0x20, 0, 0, 'B', 0}), TextEncoding::Utf16Le), "A\xE2\x82\xAC");
    EXPECT_EQ(DecodeText(Bytes({0, 'A', 0x20, 0xAC}), TextEncoding::Utf16Be), "A\xE2\x82\xAC");
    // Surrogate pair U+1F600
    EXPECT_EQ(DecodeText(Bytes({0x3D, 0xD8, 0x00, 0xDE}), TextEncoding::Utf16Le), "\xF0\x9F\x98\x80");
    // Lone surrogate -> U+FFFD; odd trailing byte ignored
    EXPECT_EQ(DecodeText(Bytes({0x00, 0xDC, 'x'}), TextEncoding::Utf16Le), "\xEF\xBF\xBD");
}

TEST(Text, BomDetection)
{
    EXPECT_EQ(DecodeText(Bytes({0xFF, 0xFE, 'h', 0, 'i', 0}), TextEncoding::Bom), "hi");
    EXPECT_EQ(DecodeText(Bytes({0xFE, 0xFF, 0, 'h', 0, 'i'}), TextEncoding::Bom), "hi");
    EXPECT_EQ(DecodeText(Bytes({0xEF, 0xBB, 0xBF, 'h', 'i'}), TextEncoding::Bom), "hi");
    EXPECT_EQ(DecodeText(Bytes({'h', 'i'}), TextEncoding::Bom), "hi") << "no BOM: UTF-8";
    EXPECT_EQ(DecodeText(Bytes({0xFF, 0xFE, 'x', 0}), TextEncoding::Utf16Le), "x") << "BOM removed";
}

TEST(Text, AppendUtf8Ranges)
{
    std::string s;
    AppendUtf8(s, 0x7F);
    AppendUtf8(s, 0x7FF);
    AppendUtf8(s, 0xFFFF);
    AppendUtf8(s, 0x10FFFF);
    AppendUtf8(s, 0x110000); // invalid -> U+FFFD
    EXPECT_EQ(s, "\x7F\xDF\xBF\xEF\xBF\xBF\xF4\x8F\xBF\xBF\xEF\xBF\xBD");
}

} // namespace
} // namespace mdf::detail
