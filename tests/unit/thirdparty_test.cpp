//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// Verifies that every vendored third-party library builds, links and works
// on the target platform (incl. big-endian CI). Replaced by real codec tests
// once mdf::detail::codec exists; kept as a cheap integration canary.

#include <gtest/gtest.h>
#include <lz4frame.h>
#include <pugixml.hpp>
#include <zlib-ng.h>
#include <zstd.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

std::vector<std::uint8_t> MakePayload()
{
    std::vector<std::uint8_t> data(64 * 1024);
    for (std::size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<std::uint8_t>((i * 7U) ^ (i >> 5U));
    }
    return data;
}

TEST(ThirdParty, ZlibNgDeflateRoundTrip)
{
    const auto input = MakePayload();

    std::vector<std::uint8_t> compressed(zng_compressBound(input.size()));
    std::size_t compressed_size = compressed.size();
    ASSERT_EQ(zng_compress(compressed.data(), &compressed_size, input.data(), input.size()), Z_OK);

    std::vector<std::uint8_t> output(input.size());
    std::size_t output_size = output.size();
    ASSERT_EQ(zng_uncompress(output.data(), &output_size, compressed.data(), compressed_size), Z_OK);
    output.resize(output_size);

    EXPECT_EQ(output, input);
}

TEST(ThirdParty, ZstdRoundTrip)
{
    const auto input = MakePayload();

    std::vector<std::uint8_t> compressed(ZSTD_compressBound(input.size()));
    const std::size_t compressed_size =
        ZSTD_compress(compressed.data(), compressed.size(), input.data(), input.size(), 3);
    ASSERT_FALSE(ZSTD_isError(compressed_size)) << ZSTD_getErrorName(compressed_size);

    std::vector<std::uint8_t> output(input.size());
    const std::size_t output_size = ZSTD_decompress(output.data(), output.size(), compressed.data(), compressed_size);
    ASSERT_FALSE(ZSTD_isError(output_size)) << ZSTD_getErrorName(output_size);
    output.resize(output_size);

    EXPECT_EQ(output, input);
}

TEST(ThirdParty, Lz4FrameRoundTrip)
{
    const auto input = MakePayload();

    std::vector<std::uint8_t> compressed(LZ4F_compressFrameBound(input.size(), nullptr));
    const std::size_t compressed_size =
        LZ4F_compressFrame(compressed.data(), compressed.size(), input.data(), input.size(), nullptr);
    ASSERT_FALSE(LZ4F_isError(compressed_size)) << LZ4F_getErrorName(compressed_size);

    LZ4F_dctx* dctx = nullptr;
    ASSERT_FALSE(LZ4F_isError(LZ4F_createDecompressionContext(&dctx, LZ4F_VERSION)));

    std::vector<std::uint8_t> output(input.size());
    std::size_t dst_size = output.size();
    std::size_t src_size = compressed_size;
    const std::size_t rc = LZ4F_decompress(dctx, output.data(), &dst_size, compressed.data(), &src_size, nullptr);
    LZ4F_freeDecompressionContext(dctx);

    ASSERT_EQ(rc, 0U) << "frame not fully decoded";
    EXPECT_EQ(src_size, compressed_size);
    output.resize(dst_size);
    EXPECT_EQ(output, input);
}

TEST(ThirdParty, PugixmlParsesMdComment)
{
    const char* xml = R"(<HDcomment><TX>Test drive</TX><common_properties>)"
                      R"(<e name="author">mdflib</e></common_properties></HDcomment>)";

    pugi::xml_document doc;
    const auto result = doc.load_string(xml);
    ASSERT_TRUE(result) << result.description();

    EXPECT_EQ(std::string(doc.child("HDcomment").child_value("TX")), "Test drive");
    const auto author = doc.select_node("//common_properties/e[@name='author']");
    ASSERT_TRUE(author);
    EXPECT_EQ(std::string(author.node().text().get()), "mdflib");
}

} // namespace
