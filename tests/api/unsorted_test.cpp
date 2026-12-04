//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// Unsorted data groups (MDF 4 with 1/2/4/8-byte record IDs and VLSD channel
// groups, MDF 3 with one or two record IDs): range reads, streaming,
// cancellation and damaged data.

#include <mdf/mdf.hpp>

#include "detail/util/endian.hpp"
#include "support/mdf3_builder.hpp"
#include "support/mdf4_builder.hpp"
#include "support/recording_logger.hpp"
#include "support/temp_file.hpp"

#include <gtest/gtest.h>

#include <bit>
#include <cstring>
#include <stop_token>

namespace {

using mdf::test::Mdf3Builder;
using mdf::test::Mdf4Builder;
using mdf::test::RecordingLogger;
using mdf::test::TempFile;
namespace d = mdf::detail;

constexpr std::uint64_t n_a = 3000; // > 2 index strides

std::string Text(std::uint64_t i)
{
    return "value " + std::to_string(i) + std::string(i % 13, '#');
}

std::uint32_t Counter(std::uint64_t i)
{
    return static_cast<std::uint32_t>(i * 7 + 1);
}

void PutId(std::vector<std::byte>& out, std::uint64_t id, std::uint8_t size)
{
    for (std::uint8_t k = 0; k < size; ++k) {
        out.push_back(static_cast<std::byte>((id >> (8U * k)) & 0xFFU));
    }
}

template <typename T>
void PutLe(std::vector<std::byte>& out, T v)
{
    const std::size_t pos = out.size();
    out.resize(pos + sizeof(T));
    d::StoreLe<T>(out.data() + pos, v);
}

/// MDF 4 unsorted data group with three channel groups:
///   A (record ID 10): time (float64), value (uint16), text (VLSD -> C)
///   B (record ID 0x1234 truncated to the ID size): counter (uint32), every third A record
///   C (record ID 3): VLSD channel group with A's text values
/// The records are split over three DT blocks at positions cutting through records.
struct Mdf4Unsorted
{
    std::vector<std::byte> bytes;
    std::uint64_t nB = 0;
};

Mdf4Unsorted BuildMdf4(std::uint8_t id_size, std::uint64_t extra_garbage = 0)
{
    const std::uint64_t id_b = id_size == 1 ? 0x34 : 0x1234;
    std::vector<std::byte> data;
    std::uint64_t vl_offset = 0;
    std::uint64_t n_b = 0;
    for (std::uint64_t i = 0; i < n_a; ++i) {
        if (i % 2 == 0) { // VL record first for even samples, after the parent for odd ones
            PutId(data, 3, id_size);
            PutLe<std::uint32_t>(data, static_cast<std::uint32_t>(Text(i).size()));
            for (const char c : Text(i)) {
                data.push_back(static_cast<std::byte>(c));
            }
        }
        PutId(data, 10, id_size);
        PutLe<double>(data, 0.001 * static_cast<double>(i));
        PutLe<std::uint16_t>(data, static_cast<std::uint16_t>(i));
        PutLe<std::uint64_t>(data, vl_offset); // as if the values were in an SD block
        vl_offset += 4 + Text(i).size();
        if (i % 2 == 1) {
            PutId(data, 3, id_size);
            PutLe<std::uint32_t>(data, static_cast<std::uint32_t>(Text(i).size()));
            for (const char c : Text(i)) {
                data.push_back(static_cast<std::byte>(c));
            }
        }
        if (i % 3 == 0) {
            PutId(data, id_b, id_size);
            PutLe<std::uint32_t>(data, Counter(n_b++));
        }
    }
    for (std::uint64_t k = 0; k < extra_garbage; ++k) {
        data.push_back(std::byte{0xEE}); // unknown record ID
    }

    Mdf4Builder b;
    const std::span<const std::byte> all(data);
    const std::size_t cut1 = data.size() / 3 + 1;
    const std::size_t cut2 = 2 * data.size() / 3 + 5;
    const auto dl = b.Dl({b.Dt(all.subspan(0, cut1)), b.Dt(all.subspan(cut1, cut2 - cut1)), b.Dt(all.subspan(cut2))});

    const std::uint64_t vl_total = vl_offset - 4 * n_a;
    const auto cg_c = b.Cg({.recordId = 3,
                            .cycleCount = n_a,
                            .flags = 0x01,
                            .dataBytes = static_cast<std::uint32_t>(vl_total),
                            .invalBytes = static_cast<std::uint32_t>(vl_total >> 32U)});
    const auto text = b.Cn({.name = b.Tx("text"), .data = cg_c, .type = 1, .dataType = 7, .byteOffset = 10,
                            .bitCount = 64});
    const auto value = b.Cn({.next = text, .name = b.Tx("value"), .byteOffset = 8, .bitCount = 16});
    const auto time = b.Cn({.next = value, .name = b.Tx("time"), .type = 2, .syncType = 1, .dataType = 4,
                            .bitCount = 64});
    const auto cg_a = b.Cg({.next = cg_c, .cnFirst = time, .recordId = 10, .cycleCount = n_a, .dataBytes = 18});
    const auto counter = b.Cn({.name = b.Tx("counter"), .bitCount = 32});
    const auto cg_b = b.Cg({.next = cg_a, .cnFirst = counter, .recordId = id_b, .cycleCount = n_b, .dataBytes = 4});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg_b, .data = dl, .recordIdSize = id_size})});
    return {b.Bytes(), n_b};
}

class UnsortedMdf4 : public testing::TestWithParam<std::tuple<std::uint8_t, mdf::IoMode>>
{};

TEST_P(UnsortedMdf4, RangeReadsAndStreaming)
{
    const auto [id_size, io_mode] = GetParam();
    const auto built = BuildMdf4(id_size);
    const TempFile file(built.bytes);
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log, .ioMode = io_mode});
    const auto dg = f.DataGroup(0);
    EXPECT_FALSE(dg.IsSorted());
    EXPECT_EQ(dg.RecordIdSize(), id_size);
    ASSERT_EQ(dg.ChannelGroupCount(), 3U);
    EXPECT_TRUE(dg.ChannelGroup(2).IsVariableLength());

    const auto value = *f.FindChannel("value");
    const auto values = value.ReadRaw();
    ASSERT_EQ(values.size(), n_a);
    for (std::uint64_t i = 0; i < n_a; ++i) {
        ASSERT_EQ(values[i], static_cast<double>(i)) << i;
    }
    const auto counters = f.FindChannel("counter")->ReadRaw();
    ASSERT_EQ(counters.size(), built.nB);
    for (std::uint64_t i = 0; i < built.nB; ++i) {
        ASSERT_EQ(counters[i], Counter(i)) << i;
    }
    const auto texts = f.FindChannel("text")->ReadText();
    ASSERT_EQ(texts.size(), n_a);
    for (std::uint64_t i = 0; i < n_a; ++i) {
        ASSERT_EQ(texts[i], Text(i)) << i;
    }

    // Range reads at arbitrary positions, crossing index entries and data blocks.
    for (const mdf::SampleRange range :
         {mdf::SampleRange{0, 1}, {1023, 3}, {1024, 1}, {2047, 1000}, {2999, 5}, {1500, 0}}) {
        const auto part = value.ReadRaw(range);
        ASSERT_EQ(part.size(), std::min<std::uint64_t>(range.count, n_a - range.first));
        for (std::size_t k = 0; k < part.size(); ++k) {
            EXPECT_EQ(part[k], static_cast<double>(range.first + k));
        }
        const auto part_texts = f.FindChannel("text")->ReadText(range);
        for (std::size_t k = 0; k < part_texts.size(); ++k) {
            EXPECT_EQ(part_texts[k], Text(range.first + k));
        }
    }

    // Streaming over the group gives the same values.
    const auto group = dg.ChannelGroup(1);
    mdf::SampleReader reader(group, {*group.FindChannel("time"), value}, {}, 777);
    std::uint64_t seen = 0;
    while (reader.Next()) {
        for (std::size_t k = 0; k < reader.ChunkSampleCount(); ++k) {
            ASSERT_EQ(reader.Raw(1)[k], static_cast<double>(seen));
            ASSERT_DOUBLE_EQ(reader.Physical(0)[k], 0.001 * static_cast<double>(seen));
            ++seen;
        }
    }
    EXPECT_EQ(seen, n_a);
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
}

TEST_P(UnsortedMdf4, SampleReaderSeeksForwardAndBackward)
{
    const auto [id_size, io_mode] = GetParam();
    const TempFile file(BuildMdf4(id_size).bytes);
    const auto f = mdf::File::Open(file.Path(), {.ioMode = io_mode});
    const auto group = f.DataGroup(0).ChannelGroup(1);
    const auto value = *group.FindChannel("value");
    const auto all = value.ReadPhysical();
    ASSERT_EQ(all.size(), n_a);

    // Forward across index entries, then backward to earlier entries and within one.
    mdf::SampleReader reader(group, {value}, {0, 1}, 5);
    for (const mdf::SampleRange range : {mdf::SampleRange{10, 3}, {1500, 4}, {2990, 20}, {1030, 2}, {5, 3},
                                         {1023, 3}, {1022, 1}}) {
        reader.Seek(range);
        std::uint64_t next = range.first;
        while (reader.Next()) {
            ASSERT_EQ(reader.ChunkFirstSample(), next);
            for (std::size_t k = 0; k < reader.ChunkSampleCount(); ++k) {
                ASSERT_EQ(reader.Physical(0)[k], all[next + k]) << range.first << '+' << next - range.first + k;
            }
            next += reader.ChunkSampleCount();
        }
        EXPECT_EQ(next, std::min<std::uint64_t>(range.first + range.count, n_a)) << range.first;
    }
}

INSTANTIATE_TEST_SUITE_P(, UnsortedMdf4,
                         testing::Combine(testing::Values<std::uint8_t>(1, 2, 4, 8),
                                          testing::Values(mdf::IoMode::MemoryMapped, mdf::IoMode::Buffered)));

TEST(Unsorted, IndexBuildCanBeCancelled)
{
    const TempFile file(BuildMdf4(2).bytes);
    const auto f = mdf::File::Open(file.Path());
    std::stop_source stop;
    stop.request_stop();
    EXPECT_THROW((void)f.FindChannel("value")->ReadRaw({}, stop.get_token()), mdf::OperationCancelled);
    EXPECT_THROW((void)f.FindChannel("value")->AvailableSampleCount(stop.get_token()), mdf::OperationCancelled);
    // A cancelled build is not cached: the next read builds the index.
    EXPECT_EQ(f.FindChannel("value")->ReadRaw().size(), n_a);
    EXPECT_EQ(f.FindChannel("counter")->AvailableSampleCount(), 1000U);
}

TEST(Unsorted, UnknownRecordIdEndsTheData)
{
    const TempFile file(BuildMdf4(1, 7).bytes);
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_EQ(f.FindChannel("value")->ReadRaw().size(), n_a);
    EXPECT_EQ(log.Count("unknown record ID", mdf::Severity::Warning), 1U);

    // The last record (a VL record) is cut off: it is not indexed.
    auto bytes = BuildMdf4(1).bytes;
    const TempFile partial([&] {
        // Shrink the last DT block by 3 bytes (its header length field).
        const std::size_t dl_pos = [&] {
            for (std::size_t p = bytes.size() - 8; p > 0; --p) {
                if (std::memcmp(bytes.data() + p, "##DL", 4) == 0) {
                    return p;
                }
            }
            return std::size_t{0};
        }();
        const auto last_dt = d::LoadLe<std::uint64_t>(bytes.data() + dl_pos + 24 + 8 * 3);
        const auto length = d::LoadLe<std::uint64_t>(bytes.data() + last_dt + 8);
        d::StoreLe<std::uint64_t>(bytes.data() + last_dt + 8, length - 3);
        return bytes;
    }());
    RecordingLogger log2;
    const auto g = mdf::File::Open(partial.Path(), {.logger = &log2});
    EXPECT_EQ(g.FindChannel("value")->ReadRaw().size(), n_a);
    EXPECT_EQ(log2.Count("truncated record", mdf::Severity::Warning), 1U);
    EXPECT_EQ(g.FindChannel("text")->ReadText({0, n_a - 1}).back(), Text(n_a - 2));
    EXPECT_THROW((void)g.FindChannel("text")->ReadText({n_a - 1, 1}), mdf::Error); // its VL record is missing
}

// --- MDF 3 ---------------------------------------------------------------------

class UnsortedMdf3 : public testing::TestWithParam<std::uint16_t>
{};

TEST_P(UnsortedMdf3, OneOrTwoRecordIds)
{
    const std::uint16_t record_ids = GetParam();
    Mdf3Builder b;
    // Group 1 (ID 1): time float64; group 2 (ID 2): int16, every second sample.
    std::vector<std::byte> data;
    constexpr std::uint32_t n1 = 2500;
    std::uint32_t n2 = 0;
    for (std::uint32_t i = 0; i < n1; ++i) {
        data.push_back(std::byte{1});
        PutLe<double>(data, static_cast<double>(i) * 0.5);
        if (record_ids == 2) {
            data.push_back(std::byte{1});
        }
        if (i % 2 == 0) {
            data.push_back(std::byte{2});
            PutLe<std::int16_t>(data, static_cast<std::int16_t>(-static_cast<int>(n2++)));
            if (record_ids == 2) {
                data.push_back(std::byte{2});
            }
        }
    }
    const auto raw = b.Raw(data);
    const auto cn2 = b.Cn({.shortName = "s16", .bitCount = 16, .dataType = 1});
    const auto cg2 = b.Cg({.cnFirst = cn2, .recordId = 2, .cnCount = 1, .recordSize = 2, .records = n2});
    const auto cn1 = b.Cn({.channelType = 1, .shortName = "t", .bitCount = 64, .dataType = 3});
    const auto cg1 = b.Cg({.next = cg2, .cnFirst = cn1, .recordId = 1, .cnCount = 1, .recordSize = 8, .records = n1});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg1, .data = raw, .cgCount = 2, .recordIds = record_ids}), .dgCount = 1});

    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_FALSE(f.DataGroup(0).IsSorted());
    const auto t = f.FindChannel("t")->ReadRaw();
    ASSERT_EQ(t.size(), n1);
    for (std::uint32_t i = 0; i < n1; ++i) {
        ASSERT_EQ(t[i], static_cast<double>(i) * 0.5);
    }
    const auto s = f.FindChannel("s16")->ReadRaw({1200, 50});
    ASSERT_EQ(s.size(), 50U);
    for (std::size_t k = 0; k < s.size(); ++k) {
        EXPECT_EQ(s[k], -static_cast<double>(1200 + k));
    }
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
}

INSTANTIATE_TEST_SUITE_P(, UnsortedMdf3, testing::Values<std::uint16_t>(1, 2));

} // namespace
