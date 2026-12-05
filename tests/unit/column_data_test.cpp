//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// Column-oriented data (LD/DV/DI) with compressed blocks, and the block cache
// behaviour that makes the layout worthwhile: reading one channel decompresses
// only that channel's blocks. The data is compressed with detail::Compress, so
// these tests live with the internal unit tests.

#include <mdf/mdf.hpp>

#include "detail/access.hpp"
#include "detail/codec/codec.hpp"
#include "detail/file_impl.hpp"
#include "detail/util/endian.hpp"
#include "support/mdf4_builder.hpp"
#include "support/recording_logger.hpp"
#include "support/temp_file.hpp"

#include <gtest/gtest.h>

namespace mdf {
namespace {

using detail::ZipType;
using test::Mdf4Builder;
using test::TempFile;

std::uint64_t Zipped(Mdf4Builder& b, std::string_view type, ZipType zip, std::span<const std::byte> data,
                     std::uint32_t parameter)
{
    const auto compressed = detail::Compress(zip, data, parameter);
    return b.Dz(type, static_cast<std::uint8_t>(zip), detail::IsTransposed(zip) ? parameter : 0, data.size(),
                compressed);
}

constexpr std::size_t per_block = 500;
constexpr ZipType zips[] = {ZipType::Deflate, ZipType::TransposedDeflate, ZipType::Zstd,
                            ZipType::TransposedZstd, ZipType::Lz4,     ZipType::TransposedLz4};
constexpr std::size_t block_count = std::size(zips) + 1; // plus one plain block
constexpr std::size_t n = per_block * block_count;

std::uint32_t ValueOf(std::size_t i)
{
    return static_cast<std::uint32_t>(i * 7 % 1000);
}

/// One uint32 channel (16-bit invalidation bytes, bit 9) in LD -> DV/DI blocks: each zip
/// type once for DV and DI, plus one plain block pair.
std::vector<std::byte> BuildZippedColumns()
{
    Mdf4Builder b(430);
    std::vector<std::uint64_t> values;
    std::vector<std::uint64_t> inval;
    std::vector<std::uint64_t> offsets;
    for (std::size_t k = 0; k < block_count; ++k) {
        std::vector<std::byte> v(per_block * 4);
        std::vector<std::byte> iv(per_block * 2);
        for (std::size_t i = 0; i < per_block; ++i) {
            const std::size_t sample = k * per_block + i;
            detail::StoreLe<std::uint32_t>(v.data() + i * 4, ValueOf(sample));
            detail::StoreLe<std::uint16_t>(iv.data() + i * 2, sample % 3 == 0 ? 0x0200U : 0U);
        }
        offsets.push_back(k * per_block);
        if (k == 3) {
            values.push_back(b.Dv(v));
            inval.push_back(b.Di(iv));
        } else {
            const auto zip = zips[k < 3 ? k : k - 1];
            values.push_back(Zipped(b, "DV", zip, v, 4));
            inval.push_back(Zipped(b, "DI", zip, iv, 2));
        }
    }
    const auto ld = b.Ld({.data = values, .inval = inval, .offsets = offsets});
    const auto cn = b.Cn({.name = b.Tx("v"), .bitCount = 32, .flags = 0x02, .invalBitPos = 9});
    const auto cg = b.Cg({.cnFirst = cn, .cycleCount = n, .dataBytes = 4, .invalBytes = 2});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = ld})});
    return b.Bytes();
}

TEST(ColumnData, CompressedValueAndInvalidationBlocks)
{
    const TempFile file(BuildZippedColumns(), ".mf4");
    for (const auto mode : {IoMode::MemoryMapped, IoMode::Buffered}) {
        test::RecordingLogger log;
        const auto f = File::Open(file.Path(), {.logger = &log, .ioMode = mode});
        const auto v = *f.FindChannel("v");
        const auto values = v.ReadRaw();
        const auto invalid = v.ReadInvalid();
        ASSERT_EQ(values.size(), n);
        for (std::size_t i = 0; i < n; ++i) {
            ASSERT_EQ(values[i], ValueOf(i)) << i;
            ASSERT_EQ(invalid[i] != 0, i % 3 == 0) << i;
        }
        // Chunks crossing the block boundaries.
        SampleReader reader(v.Group(), {v}, {per_block - 7, 3 * per_block}, 333);
        std::size_t seen = per_block - 7;
        while (reader.Next()) {
            for (std::size_t k = 0; k < reader.ChunkSampleCount(); ++k, ++seen) {
                ASSERT_EQ(reader.Raw(0)[k], ValueOf(seen));
                ASSERT_EQ(reader.Invalid(0)[k] != 0, seen % 3 == 0);
            }
        }
        EXPECT_EQ(seen, 4 * per_block - 7);
        EXPECT_EQ(log.CountAtLeast(Severity::Warning), 0U);
    }
}

TEST(ColumnData, VariableLengthDataInZippedVdBlock)
{
    // VLSC channel whose VD data is a DZ block; size channel in the same record.
    std::vector<std::byte> vd;
    std::vector<std::byte> records;
    for (std::size_t i = 0; i < 200; ++i) {
        const std::string text = "value " + std::to_string(i);
        std::vector<std::byte> r(12);
        detail::StoreLe<std::uint64_t>(r.data(), vd.size());
        detail::StoreLe<std::uint32_t>(r.data() + 8, static_cast<std::uint32_t>(text.size()));
        records.insert(records.end(), r.begin(), r.end());
        for (const char c : text) {
            vd.push_back(static_cast<std::byte>(c));
        }
    }
    Mdf4Builder b(430);
    const auto dz = Zipped(b, "VD", ZipType::Zstd, vd, 0);
    const auto size = b.Cn({.name = b.Tx("size"), .byteOffset = 8, .bitCount = 32});
    const auto text = b.Cn({.next = size, .name = b.Tx("text"), .data = dz, .extraLinks = {size}, .type = 7,
                            .dataType = 7, .bitCount = 64});
    const auto cg = b.Cg({.cnFirst = text, .cycleCount = 200, .dataBytes = 12});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(records)})});
    const TempFile file(b.Bytes(), ".mf4");
    test::RecordingLogger log;
    const auto f = File::Open(file.Path(), {.logger = &log});
    const auto texts = f.FindChannel("text")->ReadText();
    ASSERT_EQ(texts.size(), 200U);
    EXPECT_EQ(texts[0], "value 0");
    EXPECT_EQ(texts[199], "value 199");
    EXPECT_EQ(log.CountAtLeast(Severity::Warning), 0U);
}

TEST(ColumnData, ReadingOneChannelDecompressesOnlyItsBlocks)
{
    constexpr std::size_t channels = 100;
    constexpr std::size_t records = 20000;
    constexpr std::size_t block_size = 16384; // 4096 uint32 values: 5 blocks per channel
    const TempFile file(".mf4");
    {
        auto writer = Writer::Create(file.Path(), {.compression = {.algorithm = CompressionAlgorithm::Deflate},
                                                   .blockSize = block_size,
                                                   .layout = DataLayout::Column});
        auto group = writer.AddChannelGroup("wide");
        (void)group.AddChannel(ChannelSpec::Time());
        for (std::size_t c = 0; c < channels; ++c) {
            (void)group.AddChannel(ChannelSpec::Numeric("c" + std::to_string(c), DataType::UnsignedLe, 32));
        }
        std::vector<double> row(channels + 1);
        for (std::size_t i = 0; i < records; ++i) {
            row[0] = 0.001 * static_cast<double>(i);
            for (std::size_t c = 0; c < channels; ++c) {
                row[c + 1] = static_cast<double>((i + c) % 16);
            }
            group.AppendRecord(row);
        }
        writer.Finalize();
    }
    const auto f = File::Open(file.Path());
    const auto& cache = *detail::Access::Impl(f)->cache;
    const auto values = f.FindChannel("c42")->ReadRaw();
    ASSERT_EQ(values.size(), records);
    EXPECT_EQ(values[12345], static_cast<double>((12345 + 42) % 16));
    EXPECT_EQ(cache.GetStats().misses, (records * 4 + block_size - 1) / block_size);
}

} // namespace
} // namespace mdf
