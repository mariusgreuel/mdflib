//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// Reading compressed data (DZ / HL blocks) end to end. The data is compressed
// with detail::Compress, so these tests live with the internal unit tests.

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

constexpr std::size_t record_size = 12; // f64 time, u32 counter
constexpr std::size_t records_per_block = 1000;
constexpr std::size_t block_count = 4;
constexpr std::size_t n_records = records_per_block * block_count;

std::vector<std::byte> RecordBytes(std::size_t first, std::size_t count)
{
    std::vector<std::byte> v(count * record_size);
    for (std::size_t i = 0; i < count; ++i) {
        detail::StoreLe<double>(v.data() + i * record_size, static_cast<double>(first + i) * 0.001);
        detail::StoreLe<std::uint32_t>(v.data() + i * record_size + 8, static_cast<std::uint32_t>((first + i) * 3));
    }
    return v;
}

std::uint64_t ZippedBlock(Mdf4Builder& b, std::string_view type, ZipType zip, std::span<const std::byte> data,
                          std::uint32_t parameter)
{
    const auto compressed = detail::Compress(zip, data, parameter);
    return b.Dz(type, static_cast<std::uint8_t>(zip), detail::IsTransposed(zip) ? parameter : 0, data.size(),
                compressed);
}

/// time + counter channels; records stored as HL -> DL -> four blocks:
/// transposed deflate, plain DT (a list may mix DZ and plain blocks), zstd,
/// transposed lz4.
struct CompressedFile
{
    Mdf4Builder b{430};
    std::uint64_t blocks[block_count]{};

    CompressedFile()
    {
        constexpr ZipType zips[] = {ZipType::TransposedDeflate, ZipType::Deflate, ZipType::Zstd,
                                    ZipType::TransposedLz4};
        for (std::size_t k = 0; k < block_count; ++k) {
            const auto data = RecordBytes(k * records_per_block, records_per_block);
            blocks[k] = k == 1 ? b.Dt(data) : ZippedBlock(b, "DT", zips[k], data, record_size);
        }
        const auto hl = b.Hl(b.Dl({blocks[0], blocks[1], blocks[2], blocks[3]}), 1);

        const auto cn_counter = b.Cn({.name = b.Tx("counter"), .byteOffset = 8, .bitCount = 32});
        const auto cn_time =
            b.Cn({.next = cn_counter, .name = b.Tx("time"), .type = 2, .syncType = 1, .dataType = 4, .bitCount = 64});
        const auto cg = b.Cg({.cnFirst = cn_time, .cycleCount = n_records, .dataBytes = record_size});
        b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = hl})});
    }
};

TEST(CompressedData, AllZipTypesInOneList)
{
    const CompressedFile f;
    const TempFile file(f.b.Bytes(), ".mf4");
    test::RecordingLogger log;
    const auto mdf = File::Open(file.Path(), {.logger = &log});

    const auto time = mdf.FindChannel("time")->ReadPhysical();
    const auto counter = mdf.FindChannel("counter")->ReadRaw();
    ASSERT_EQ(time.size(), n_records);
    for (std::size_t i = 0; i < n_records; ++i) {
        ASSERT_EQ(time[i], static_cast<double>(i) * 0.001) << i;
        ASSERT_EQ(counter[i], static_cast<double>(i * 3)) << i;
    }
    EXPECT_EQ(log.CountAtLeast(Severity::Warning), 0U);

    // Streaming with chunks crossing compressed block boundaries.
    const auto group = mdf.DataGroup(0).ChannelGroup(0);
    SampleReader reader(group, {*group.FindChannel("counter")}, {}, 777);
    std::vector<double> streamed;
    while (reader.Next()) {
        streamed.insert(streamed.end(), reader.Raw(0).begin(), reader.Raw(0).end());
    }
    EXPECT_EQ(streamed, counter);
}

TEST(CompressedData, RandomAccessDecompressesOnlyNeededBlocks)
{
    const CompressedFile f;
    const TempFile file(f.b.Bytes(), ".mf4");
    const auto mdf = File::Open(file.Path());
    const auto& cache = *detail::Access::Impl(mdf)->cache;

    const auto counter = mdf.FindChannel("counter");
    EXPECT_EQ(counter->ReadRaw({3 * records_per_block + 5, 2}), (std::vector<double>{9015.0, 9018.0}));
    EXPECT_EQ(cache.GetStats().misses, 1U) << "only the last block was decompressed";

    // Same block again: served from the cache.
    EXPECT_EQ(counter->ReadRaw({3 * records_per_block, 1})[0], 9000.0);
    EXPECT_EQ(cache.GetStats().misses, 1U);
    EXPECT_GE(cache.GetStats().hits, 1U);

    // A range spanning blocks 0..2 decompresses blocks 0 and 2 (block 1 is plain DT).
    (void)counter->ReadRaw({records_per_block - 1, records_per_block + 2});
    EXPECT_EQ(cache.GetStats().misses, 3U);
    EXPECT_EQ(cache.GetStats().entries, 3U);
}

TEST(CompressedData, CacheBudgetIsRespected)
{
    const CompressedFile f;
    const TempFile file(f.b.Bytes(), ".mf4");
    // Budget for about one decompressed block (12000 bytes).
    const auto mdf = File::Open(file.Path(), {.blockCacheSize = 15000});
    const auto& cache = *detail::Access::Impl(mdf)->cache;
    EXPECT_EQ(mdf.FindChannel("counter")->ReadRaw().size(), n_records);
    EXPECT_LE(cache.GetStats().bytes, 15000U);
    EXPECT_EQ(cache.GetStats().entries, 1U);

    const auto no_cache = File::Open(file.Path(), {.blockCacheSize = 0});
    EXPECT_EQ(no_cache.FindChannel("time")->ReadPhysical().size(), n_records);
    EXPECT_EQ(detail::Access::Impl(no_cache)->cache->GetStats().entries, 0U);
}

TEST(CompressedData, SingleDzBlockWithoutList)
{
    Mdf4Builder b{430};
    const auto data = RecordBytes(0, 50);
    const auto dz = ZippedBlock(b, "DT", ZipType::TransposedZstd, data, record_size);
    const auto cn = b.Cn({.name = b.Tx("counter"), .byteOffset = 8, .bitCount = 32});
    const auto cg = b.Cg({.cnFirst = cn, .cycleCount = 50, .dataBytes = record_size});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = dz})});
    const TempFile file(b.Bytes());
    EXPECT_EQ(File::Open(file.Path()).FindChannel("counter")->ReadRaw()[49], 147.0);
}

TEST(CompressedData, CompressedSignalData)
{
    Mdf4Builder b{430};
    std::vector<std::byte> sd;
    std::vector<std::byte> records;
    std::vector<std::string> values;
    for (std::size_t i = 0; i < 200; ++i) {
        values.push_back("string number " + std::to_string(i));
        std::byte offset[4];
        detail::StoreLe<std::uint32_t>(offset, static_cast<std::uint32_t>(sd.size()));
        records.insert(records.end(), offset, offset + 4);
        std::byte length[4];
        detail::StoreLe<std::uint32_t>(length, static_cast<std::uint32_t>(values.back().size()));
        sd.insert(sd.end(), length, length + 4);
        const auto* p = reinterpret_cast<const std::byte*>(values.back().data());
        sd.insert(sd.end(), p, p + values.back().size());
    }
    // Signal data as HL -> DL -> two DZ(SD) blocks split mid-value.
    const std::span<const std::byte> all(sd);
    const auto sd1 = ZippedBlock(b, "SD", ZipType::Lz4, all.first(1000), 0);
    const auto sd2 = ZippedBlock(b, "SD", ZipType::Deflate, all.subspan(1000), 0);
    const auto sd_list = b.Hl(b.Dl({sd1, sd2}), 4);
    const auto cn = b.Cn({.name = b.Tx("s"), .data = sd_list, .type = 1, .dataType = 7, .bitCount = 32});
    const auto cg = b.Cg({.cnFirst = cn, .cycleCount = 200, .dataBytes = 4});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = ZippedBlock(b, "DT", ZipType::Zstd, records, 0)})});

    const TempFile file(b.Bytes());
    EXPECT_EQ(File::Open(file.Path()).FindChannel("s")->ReadText(), values);
}

// --- error handling ------------------------------------------------------------

Error ReadError(const std::vector<std::byte>& bytes)
{
    const TempFile file(bytes);
    const auto mdf = File::Open(file.Path());
    try {
        (void)mdf.FindChannel("counter")->ReadRaw();
    } catch (const Error& e) {
        return e;
    }
    throw std::runtime_error("expected mdf::Error");
}

TEST(CompressedData, CorruptBlockIsDecompressionErrorWithOffset)
{
    CompressedFile f;
    auto bytes = f.b.Bytes();
    // Overwrite the middle of the compressed data of block 0 (transposed deflate).
    const std::size_t data_start = f.blocks[0] + 24 + 24;
    for (std::size_t i = data_start + 10; i < data_start + 40; ++i) {
        bytes[i] = std::byte{0xAA};
    }
    const auto e = ReadError(bytes);
    EXPECT_EQ(e.code(), errc::DecompressionError) << e.what();
    EXPECT_EQ(e.FileOffset(), f.blocks[0]);
}

TEST(CompressedData, InvalidStructureIsReported)
{
    const auto make = [](auto&& data_link) {
        Mdf4Builder b{430};
        const auto data = data_link(b);
        const auto cn = b.Cn({.name = b.Tx("counter"), .bitCount = 8});
        const auto cg = b.Cg({.cnFirst = cn, .cycleCount = 1, .dataBytes = 1});
        b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = data})});
        return b.Bytes();
    };
    const std::vector<std::byte> one{std::byte{7}};

    // Unknown HL flag or zip type: reader must not process the list.
    EXPECT_EQ(ReadError(make([&](Mdf4Builder& b) { return b.Hl(b.Dl({b.Dt(one)}), 0, 0x0100); })).code(),
              errc::UnsupportedFeature);
    EXPECT_EQ(ReadError(make([&](Mdf4Builder& b) { return b.Hl(b.Dl({b.Dt(one)}), 9); })).code(),
              errc::UnsupportedFeature);
    // DZ replacing the wrong block type.
    EXPECT_EQ(ReadError(make([&](Mdf4Builder& b) { return ZippedBlock(b, "SD", ZipType::Zstd, one, 0); })).code(),
              errc::InvalidLink);
    // dz_data_length larger than the block.
    EXPECT_EQ(ReadError(make([&](Mdf4Builder& b) {
                  const auto dz = ZippedBlock(b, "DT", ZipType::Zstd, one, 0);
                  detail::StoreLe<std::uint64_t>(b.Raw().data() + dz + 24 + 16, 1000);
                  return dz;
              })).code(),
              errc::FormatError);
    // HL pointing to something other than a DL.
    EXPECT_EQ(ReadError(make([&](Mdf4Builder& b) { return b.Hl(b.Dt(one), 0); })).code(), errc::InvalidLink);
}

} // namespace
} // namespace mdf
