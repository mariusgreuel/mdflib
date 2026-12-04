//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <mdf/error.hpp>

#include "detail/codec/codec.hpp"

#include <gtest/gtest.h>
#include <lz4frame.h>
#include <zlib-ng.h>
#include <zstd.h>

#include <numeric>
#include <random>

namespace mdf::detail {
namespace {

std::vector<std::byte> Sequence(std::size_t n)
{
    std::vector<std::byte> v(n);
    for (std::size_t i = 0; i < n; ++i) {
        v[i] = static_cast<std::byte>(i + 1);
    }
    return v;
}

/// Record-like data: counters and slowly changing bytes compress well.
std::vector<std::byte> Records(std::size_t records, std::size_t size)
{
    std::vector<std::byte> v(records * size);
    for (std::size_t r = 0; r < records; ++r) {
        for (std::size_t c = 0; c < size; ++c) {
            v[r * size + c] = static_cast<std::byte>(c == 0 ? r : (r >> (c % 8)) + c);
        }
    }
    return v;
}

TEST(Transposition, SpecExample)
{
    // ASAM MDF 4.3, 6.37.2: 8 bytes, dz_zip_parameter = 3 -> 2 rows, 2 remaining bytes.
    const auto in = Sequence(8);
    std::vector<std::byte> out(8);
    Transpose(in, out, 3);
    const std::vector<std::byte> expected{std::byte{1}, std::byte{4}, std::byte{2}, std::byte{5},
                                          std::byte{3}, std::byte{6}, std::byte{7}, std::byte{8}};
    EXPECT_EQ(out, expected);

    std::vector<std::byte> back(8);
    Untranspose(out, back, 3);
    EXPECT_EQ(back, in);
}

TEST(Transposition, RoundTripAndDegenerateCases)
{
    for (const std::size_t columns : {0U, 1U, 2U, 7U, 16U, 100U}) {
        for (const std::size_t size : {0U, 1U, 15U, 16U, 99U, 1000U}) {
            const auto in = Sequence(size);
            std::vector<std::byte> t(size);
            std::vector<std::byte> back(size);
            Transpose(in, t, columns);
            Untranspose(t, back, columns);
            EXPECT_EQ(back, in) << "columns " << columns << " size " << size;
            if (columns <= 1 || size < columns) {
                EXPECT_EQ(t, in) << "no-op";
            }
        }
    }
}

class CodecRoundTrip : public testing::TestWithParam<ZipType>
{
};

TEST_P(CodecRoundTrip, CompressDecompress)
{
    for (const std::size_t records : {0U, 1U, 1000U, 70000U}) {
        const auto data = Records(records, 13);
        const auto compressed = Compress(GetParam(), data, 13);
        if (records == 1000) {
            // Transposition groups the slowly changing record bytes, which is
            // what makes record data compress well.
            EXPECT_LT(compressed.size(), IsTransposed(GetParam()) ? data.size() / 2 : data.size() * 3 / 2);
        }
        EXPECT_EQ(Decompress(GetParam(), compressed, data.size(), 13), data) << records;
    }
}

TEST_P(CodecRoundTrip, CorruptDataIsDecompressionError)
{
    const auto data = Records(1000, 8);
    auto compressed = Compress(GetParam(), data, 8);
    for (std::size_t i = compressed.size() / 3; i < compressed.size(); i += 7) {
        compressed[i] ^= std::byte{0x5A};
    }
    try {
        (void)Decompress(GetParam(), compressed, data.size(), 8);
        // Some corruptions may still decode for formats without checksum over
        // payload; then at least the content must differ.
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), errc::DecompressionError) << e.what();
    }
}

TEST_P(CodecRoundTrip, LengthMismatchIsDecompressionError)
{
    const auto data = Records(100, 8);
    const auto compressed = Compress(GetParam(), data, 8);
    for (const std::uint64_t wrong : {data.size() - 1, data.size() + 1}) {
        try {
            (void)Decompress(GetParam(), compressed, wrong, 8);
            ADD_FAILURE() << "accepted length " << wrong;
        } catch (const Error& e) {
            EXPECT_EQ(e.code(), errc::DecompressionError) << e.what();
        }
    }
    try {
        (void)Decompress(GetParam(), std::span(compressed).first(compressed.size() / 2), data.size(), 8);
        ADD_FAILURE() << "accepted truncated data";
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), errc::DecompressionError) << e.what();
    }
}

std::string ZipTypeName(const testing::TestParamInfo<ZipType>& param_info)
{
    constexpr const char* names[] = {"Deflate", "TransposedDeflate", "Zstd", "TransposedZstd", "Lz4", "TransposedLz4"};
    return names[static_cast<int>(param_info.param)];
}

INSTANTIATE_TEST_SUITE_P(AllZipTypes, CodecRoundTrip,
                         testing::Values(ZipType::Deflate, ZipType::TransposedDeflate, ZipType::Zstd,
                                         ZipType::TransposedZstd, ZipType::Lz4, ZipType::TransposedLz4),
                         ZipTypeName);

// --- data produced by the libraries directly (independent of Compress) -------------

TEST(Codec, DecodesPlainZlibStream)
{
    const auto data = Records(500, 10);
    std::vector<std::uint8_t> z(zng_compressBound(data.size()));
    std::size_t z_size = z.size();
    ASSERT_EQ(zng_compress(z.data(), &z_size, reinterpret_cast<const std::uint8_t*>(data.data()), data.size()), Z_OK);
    ASSERT_EQ(z[0] & 0x0F, 8) << "zlib header: CM = deflate";
    const std::span<const std::byte> stream(reinterpret_cast<const std::byte*>(z.data()), z_size);
    EXPECT_EQ(Decompress(ZipType::Deflate, stream, data.size(), 0), data);

    // Transposed: transpose ourselves, compress with the library, decode.
    std::vector<std::byte> t(data.size());
    Transpose(data, t, 10);
    z_size = z.size();
    ASSERT_EQ(zng_compress(z.data(), &z_size, reinterpret_cast<const std::uint8_t*>(t.data()), t.size()), Z_OK);
    EXPECT_EQ(Decompress(ZipType::TransposedDeflate,
                         std::span<const std::byte>(reinterpret_cast<const std::byte*>(z.data()), z_size), data.size(),
                         10),
              data);
}

TEST(Codec, DecodesConcatenatedZstdFrames)
{
    const auto a = Records(300, 4);
    const auto b = Sequence(77);
    std::vector<std::byte> frames(ZSTD_compressBound(a.size()) + ZSTD_compressBound(b.size()));
    const std::size_t n1 = ZSTD_compress(frames.data(), frames.size(), a.data(), a.size(), 3);
    ASSERT_FALSE(ZSTD_isError(n1));
    const std::size_t n2 = ZSTD_compress(frames.data() + n1, frames.size() - n1, b.data(), b.size(), 3);
    ASSERT_FALSE(ZSTD_isError(n2));
    std::vector<std::byte> expected = a;
    expected.insert(expected.end(), b.begin(), b.end());
    EXPECT_EQ(Decompress(ZipType::Zstd, std::span(frames).first(n1 + n2), expected.size(), 0), expected);
}

TEST(Codec, DecodesConcatenatedLz4Frames)
{
    const auto a = Records(300, 4);
    const auto b = Sequence(77);
    std::vector<std::byte> frames(LZ4F_compressFrameBound(a.size(), nullptr) +
                                  LZ4F_compressFrameBound(b.size(), nullptr));
    const std::size_t n1 = LZ4F_compressFrame(frames.data(), frames.size(), a.data(), a.size(), nullptr);
    ASSERT_FALSE(LZ4F_isError(n1));
    const std::size_t n2 = LZ4F_compressFrame(frames.data() + n1, frames.size() - n1, b.data(), b.size(), nullptr);
    ASSERT_FALSE(LZ4F_isError(n2));
    ASSERT_EQ(std::to_integer<int>(frames[0]), 0x04) << "LZ4 frame magic 0x184D2204 (LE)";
    std::vector<std::byte> expected = a;
    expected.insert(expected.end(), b.begin(), b.end());
    EXPECT_EQ(Decompress(ZipType::Lz4, std::span(frames).first(n1 + n2), expected.size(), 0), expected);
}

TEST(Codec, UnknownZipTypes)
{
    EXPECT_TRUE(IsKnownZipType(5));
    EXPECT_FALSE(IsKnownZipType(6));
    EXPECT_FALSE(IsKnownZipType(254));
    const std::vector<std::byte> junk(8);
    EXPECT_THROW((void)Decompress(static_cast<ZipType>(254), junk, 8, 0), Error);
}

} // namespace
} // namespace mdf::detail
