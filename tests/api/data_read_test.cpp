//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// Reading channel data through the public API. Files are assembled with
// Mdf4Builder; record bytes are written with the bit field helpers.

#include <mdf/mdf.hpp>

#include "detail/data/bit_field.hpp"
#include "detail/util/endian.hpp"
#include "detail/util/float16.hpp"
#include "support/mdf4_builder.hpp"
#include "support/recording_logger.hpp"
#include "support/temp_file.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <stop_token>

namespace {

using mdf::test::Mdf4Builder;
using mdf::test::RecordingLogger;
using mdf::test::TempFile;
namespace d = mdf::detail;

constexpr std::size_t n_records = 10;
constexpr std::size_t record_size = 41; // 40 data bytes + 1 invalidation byte

std::string VlsdValue(std::size_t i)
{
    return "value " + std::to_string(i) + std::string(i, '+');
}

/// One data group / channel group with 13 channels covering all value classes.
/// Records are split over three DT blocks at offsets that cut through records;
/// VLSD values are split over two SD blocks.
std::vector<std::byte> BuildDataFile()
{
    Mdf4Builder b(420);

    // --- signal data (two SD blocks in a DL) ---
    std::vector<std::string> first_values;
    std::vector<std::string> second_values;
    for (std::size_t i = 0; i < n_records; ++i) {
        (i < 4 ? first_values : second_values).push_back(VlsdValue(i));
    }
    std::vector<std::uint64_t> offsets;
    std::vector<std::uint64_t> second_offsets;
    const auto sd1 = b.Sd(first_values, &offsets);
    const auto sd2 = b.Sd(second_values, &second_offsets);
    std::uint64_t first_size = 0;
    for (const auto& v : first_values) {
        first_size += 4 + v.size();
    }
    for (const auto o : second_offsets) {
        offsets.push_back(first_size + o);
    }
    const auto sd_list = b.Dl({sd1, sd2});

    // --- records ---
    std::vector<std::byte> records(n_records * record_size);
    for (std::size_t i = 0; i < n_records; ++i) {
        std::byte* r = records.data() + i * record_size;
        d::StoreLe<double>(r, static_cast<double>(i) * 0.5);
        d::StoreBe<std::uint16_t>(r + 8, static_cast<std::uint16_t>(1000 + i));
        d::WriteBits(r, {10, 0, 4, std::endian::little}, i % 16);
        d::WriteBits(r, {10, 4, 4, std::endian::little},
                     static_cast<std::uint64_t>(static_cast<std::int64_t>(i % 16) - 8));
        d::StoreLe<std::uint16_t>(r + 11, d::DoubleToHalf(static_cast<double>(i) * 0.25));
        d::StoreBe<float>(r + 13, -1.5F * static_cast<float>(i));
        d::StoreLe<std::int32_t>(r + 17, -static_cast<std::int32_t>(i));
        r[21] = std::byte{'a'};
        r[22] = std::byte{0xE4}; // Latin-1 a-umlaut
        r[23] = static_cast<std::byte>('0' + i);
        r[24] = std::byte{0};
        d::StoreLe<std::uint32_t>(r + 25, static_cast<std::uint32_t>(offsets[i]));
        r[29] = static_cast<std::byte>(i % 3);
        r[30] = static_cast<std::byte>(i);
        r[31] = std::byte{0xFF};
        d::StoreLe<std::uint64_t>(r + 32, (std::uint64_t{1} << 60U) + i);
        r[40] = (i % 2 != 0) ? std::byte{0x01} : std::byte{0x00};
    }
    const std::span<const std::byte> all(records);
    const auto dt1 = b.Dt(all.subspan(0, 100));
    const auto dt2 = b.Dt(all.subspan(100, 150));
    const auto dt3 = b.Dt(all.subspan(250));
    const auto dt_list = b.Dl({dt1, dt2, dt3});

    // --- conversions ---
    const auto cc_linear = b.Cc({.type = 1, .values = {10.0, 2.0}});
    const auto cc_index = b.Cc({.type = 1, .values = {100.0, 1.0}});
    const auto cc_state = b.Cc({.refs = {b.Tx("off"), b.Tx("on"), 0}, .type = 7, .values = {0, 1}});

    // --- channels ---
    const auto cn_time = b.Cn({.name = b.Tx("time"), .type = 2, .syncType = 1, .dataType = 4, .bitCount = 64});
    const auto cn_be16 =
        b.Cn({.name = b.Tx("be16"), .dataType = 1, .byteOffset = 8, .bitCount = 16, .flags = 0x02, .invalBitPos = 0});
    const auto cn_nibble = b.Cn({.name = b.Tx("nibble"), .dataType = 0, .byteOffset = 10, .bitCount = 4});
    const auto cn_s4 = b.Cn({.name = b.Tx("s4"), .dataType = 2, .bitOffset = 4, .byteOffset = 10, .bitCount = 4});
    const auto cn_half = b.Cn({.name = b.Tx("half"), .dataType = 4, .byteOffset = 11, .bitCount = 16});
    const auto cn_f32 = b.Cn({.name = b.Tx("f32be"), .dataType = 5, .byteOffset = 13, .bitCount = 32});
    const auto cn_s32 =
        b.Cn({.name = b.Tx("s32"), .conversion = cc_linear, .dataType = 2, .byteOffset = 17, .bitCount = 32});
    const auto cn_str = b.Cn({.name = b.Tx("str"), .dataType = 6, .byteOffset = 21, .bitCount = 32});
    const auto cn_vlsd =
        b.Cn({.name = b.Tx("vlsd"), .data = sd_list, .type = 1, .dataType = 7, .byteOffset = 25, .bitCount = 32});
    const auto cn_state =
        b.Cn({.name = b.Tx("state"), .conversion = cc_state, .dataType = 0, .byteOffset = 29, .bitCount = 8});
    const auto cn_blob = b.Cn({.name = b.Tx("blob"), .dataType = 10, .byteOffset = 30, .bitCount = 16});
    const auto cn_big = b.Cn({.name = b.Tx("big"), .dataType = 0, .byteOffset = 32, .bitCount = 64});
    const auto cn_idx = b.Cn({.name = b.Tx("idx"), .conversion = cc_index, .type = 6, .bitCount = 0});
    b.Chain({cn_time, cn_be16, cn_nibble, cn_s4, cn_half, cn_f32, cn_s32, cn_str, cn_vlsd, cn_state, cn_blob, cn_big,
             cn_idx});

    const auto cg = b.Cg({.cnFirst = cn_time, .cycleCount = n_records, .dataBytes = 40, .invalBytes = 1});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = dt_list})});
    return b.Bytes();
}

class DataReadTest : public testing::TestWithParam<mdf::IoMode>
{
protected:
    TempFile m_file{BuildDataFile(), ".mf4"};
    RecordingLogger m_log;
    mdf::File m_mdf = mdf::File::Open(m_file.Path(), {.logger = &m_log, .ioMode = GetParam()});

    [[nodiscard]] mdf::Channel Ch(std::string_view name) const
    {
        auto ch = m_mdf.FindChannel(name);
        if (!ch) {
            throw std::runtime_error("missing channel " + std::string(name));
        }
        return *ch;
    }
};

TEST_P(DataReadTest, SampleCount)
{
    EXPECT_EQ(Ch("time").AvailableSampleCount(), n_records);
    EXPECT_EQ(m_log.CountAtLeast(mdf::Severity::Warning), 0U);
}

TEST_P(DataReadTest, NumericRawAndPhysical)
{
    const auto time = Ch("time").ReadPhysical();
    ASSERT_EQ(time.size(), n_records);
    for (std::size_t i = 0; i < n_records; ++i) {
        const auto x = static_cast<double>(i);
        EXPECT_EQ(time[i], x * 0.5);
        EXPECT_EQ(Ch("be16").ReadRaw()[i], 1000.0 + x);
        EXPECT_EQ(Ch("nibble").ReadRaw()[i], x);
        EXPECT_EQ(Ch("s4").ReadRaw()[i], x - 8.0);
        EXPECT_EQ(Ch("half").ReadPhysical()[i], x * 0.25);
        EXPECT_EQ(Ch("f32be").ReadPhysical()[i], -1.5 * x);
        EXPECT_EQ(Ch("s32").ReadRaw()[i], -x);
        EXPECT_EQ(Ch("s32").ReadPhysical()[i], 10.0 - 2.0 * x);
        EXPECT_EQ(Ch("idx").ReadRaw()[i], x) << "virtual channel: raw = sample index";
        EXPECT_EQ(Ch("idx").ReadPhysical()[i], 100.0 + x);
    }
}

TEST_P(DataReadTest, ExactIntegers)
{
    std::vector<std::uint64_t> big(n_records);
    ASSERT_EQ(Ch("big").ReadRawInto({}, big), n_records);
    for (std::size_t i = 0; i < n_records; ++i) {
        EXPECT_EQ(big[i], (std::uint64_t{1} << 60U) + i) << "exact beyond 2^53";
    }
    std::vector<std::int64_t> s4(n_records);
    ASSERT_EQ(Ch("s4").ReadRawInto({}, s4), n_records);
    EXPECT_EQ(s4[0], -8);
    EXPECT_EQ(s4[9], 1);
    std::vector<std::int64_t> idx(3);
    EXPECT_EQ(Ch("idx").ReadRawInto({5, 3}, idx), 3U);
    EXPECT_EQ(idx, (std::vector<std::int64_t>{5, 6, 7}));
    EXPECT_THROW((void)Ch("time").ReadRawInto({}, s4), mdf::Error) << "float channel has no exact integers";
}

TEST_P(DataReadTest, TextValues)
{
    const auto str = Ch("str").ReadText();
    ASSERT_EQ(str.size(), n_records);
    EXPECT_EQ(str[3], "a\xC3\xA4"
                      "3")
        << "Latin-1 converted to UTF-8, NUL-terminated";

    const auto vlsd = Ch("vlsd").ReadText();
    for (std::size_t i = 0; i < n_records; ++i) {
        EXPECT_EQ(vlsd[i], VlsdValue(i)) << "VLSD over two SD blocks";
    }

    const auto state = Ch("state").ReadText();
    EXPECT_EQ(state[0], "off");
    EXPECT_EQ(state[1], "on");
    EXPECT_EQ(state[2], "") << "NIL link: undefined";
    EXPECT_TRUE(std::isnan(Ch("state").ReadPhysical()[0]));

    EXPECT_EQ(Ch("s32").ReadText()[2], "6");
    EXPECT_EQ(Ch("time").ReadText()[1], "0.5");
}

TEST_P(DataReadTest, BytesAndInvalidation)
{
    const auto blob = Ch("blob").ReadBytes();
    ASSERT_EQ(blob.size(), n_records);
    EXPECT_EQ(blob[7], (std::vector<std::byte>{std::byte{7}, std::byte{0xFF}}));
    EXPECT_EQ(Ch("vlsd").ReadBytes({2, 1})[0].size(), VlsdValue(2).size());
    EXPECT_EQ(Ch("be16").ReadBytes({1, 1})[0], (std::vector<std::byte>{std::byte{0x03}, std::byte{0xE9}}));
    EXPECT_TRUE(Ch("idx").ReadBytes({0, 1})[0].empty());

    const auto invalid = Ch("be16").ReadInvalid();
    for (std::size_t i = 0; i < n_records; ++i) {
        EXPECT_EQ(invalid[i], i % 2) << i;
    }
    EXPECT_EQ(Ch("time").ReadInvalid(), std::vector<std::uint8_t>(n_records, 0));
}

TEST_P(DataReadTest, RangesAreClipped)
{
    EXPECT_EQ(Ch("time").ReadPhysical({8, 100}), (std::vector<double>{4.0, 4.5}));
    EXPECT_TRUE(Ch("time").ReadPhysical({20, 5}).empty());
    EXPECT_EQ(Ch("time").ReadPhysical({3, 2}), (std::vector<double>{1.5, 2.0}));
    std::vector<double> buffer(4);
    EXPECT_EQ(Ch("time").ReadPhysicalInto({7}, buffer), 3U);
    EXPECT_EQ(buffer[2], 4.5);
}

TEST_P(DataReadTest, WrongValueKindIsRejected)
{
    for (const auto& call :
         {+[](const mdf::Channel& c) { (void)c.ReadRaw(); }, +[](const mdf::Channel& c) { (void)c.ReadPhysical(); }}) {
        try {
            call(Ch("vlsd"));
            ADD_FAILURE();
        } catch (const mdf::Error& e) {
            EXPECT_EQ(e.code(), mdf::errc::InvalidArgument);
        }
    }
    EXPECT_THROW((void)Ch("blob").ReadText(), mdf::Error);
    EXPECT_FALSE(Ch("blob").IsNumeric());
    EXPECT_TRUE(Ch("idx").IsNumeric());
}

TEST_P(DataReadTest, SampleReaderStreamsChunks)
{
    const auto group = m_mdf.DataGroup(0).ChannelGroup(0);
    mdf::SampleReader reader(group, {Ch("time"), Ch("s32"), Ch("be16")}, {1, 8}, 3);
    ASSERT_EQ(reader.ChannelCount(), 3U);

    std::vector<double> time;
    std::vector<double> s32;
    std::vector<std::uint8_t> invalid;
    std::vector<std::size_t> chunk_sizes;
    while (reader.Next()) {
        chunk_sizes.push_back(reader.ChunkSampleCount());
        EXPECT_EQ(reader.ChunkFirstSample(), 1U + time.size());
        time.insert(time.end(), reader.Physical(0).begin(), reader.Physical(0).end());
        s32.insert(s32.end(), reader.Physical(1).begin(), reader.Physical(1).end());
        invalid.insert(invalid.end(), reader.Invalid(2).begin(), reader.Invalid(2).end());
        EXPECT_EQ(reader.Raw(1)[0], -static_cast<double>(reader.ChunkFirstSample()));
    }
    EXPECT_EQ(chunk_sizes, (std::vector<std::size_t>{3, 3, 2}));
    EXPECT_EQ(time, Ch("time").ReadPhysical({1, 8}));
    EXPECT_EQ(s32, Ch("s32").ReadPhysical({1, 8}));
    EXPECT_EQ(invalid, Ch("be16").ReadInvalid({1, 8}));
    EXPECT_EQ(reader.ChunkSampleCount(), 0U);
    EXPECT_FALSE(reader.Next()) << "stays exhausted";
    EXPECT_THROW((void)reader.Raw(3), mdf::Error);
}

TEST_P(DataReadTest, SampleReaderSeeksToScatteredSamples)
{
    const auto group = m_mdf.DataGroup(0).ChannelGroup(0);
    mdf::SampleReader reader(group, {Ch("time"), Ch("s32")}, {0, 2}, 4);
    const auto all = Ch("s32").ReadPhysical();

    std::vector<double> s32;
    for (std::uint64_t i = 1; i < n_records; i += 3) { // 1, 4, 7: across DT blocks
        reader.Seek({i, 1});
        ASSERT_TRUE(reader.Next());
        EXPECT_EQ(reader.ChunkFirstSample(), i);
        ASSERT_EQ(reader.ChunkSampleCount(), 1U);
        s32.push_back(reader.Physical(1)[0]);
        EXPECT_FALSE(reader.Next()) << "the seek range is exhausted";
    }
    EXPECT_EQ(s32, (std::vector<double>{all[1], all[4], all[7]}));

    reader.Seek({8, 100}); // clipped
    ASSERT_TRUE(reader.Next());
    EXPECT_EQ(reader.ChunkSampleCount(), 2U);
    reader.Seek({n_records, 1});
    EXPECT_FALSE(reader.Next());
}

TEST_P(DataReadTest, ChannelIndexIsThePositionInTheGroup)
{
    const auto group = m_mdf.DataGroup(0).ChannelGroup(0);
    for (std::size_t i = 0; i < group.ChannelCount(); ++i) {
        EXPECT_EQ(group.Channel(i).Index(), i);
    }
    ASSERT_TRUE(group.Master().has_value());
    EXPECT_EQ(group.Channel(group.Master()->Index()).Name(), "time");
}

TEST_P(DataReadTest, SampleReaderRejectsInvalidChannels)
{
    const auto group = m_mdf.DataGroup(0).ChannelGroup(0);
    try {
        mdf::SampleReader reader(group, {Ch("str")});
        FAIL();
    } catch (const mdf::Error& e) {
        EXPECT_EQ(e.code(), mdf::errc::InvalidArgument);
    }
}

TEST_P(DataReadTest, Cancellation)
{
    std::stop_source stop;
    stop.request_stop();
    EXPECT_THROW((void)Ch("time").ReadPhysical({}, stop.get_token()), mdf::OperationCancelled);
    mdf::SampleReader reader(m_mdf.DataGroup(0).ChannelGroup(0), {Ch("time")});
    EXPECT_THROW((void)reader.Next(stop.get_token()), mdf::OperationCancelled);
}

INSTANTIATE_TEST_SUITE_P(IoModes, DataReadTest, testing::Values(mdf::IoMode::MemoryMapped, mdf::IoMode::Buffered),
                         [](const testing::TestParamInfo<mdf::IoMode>& param_info) {
                             return param_info.param == mdf::IoMode::Buffered ? std::string("Buffered")
                                                                              : std::string("MemoryMapped");
                         });

// --- data layouts and error cases ------------------------------------------------

/// Simple group: one uint8 channel "v" with value i, `records` records stored
/// in the block(s) built by `data` (which receives the record bytes).
template <typename MakeData>
std::vector<std::byte> SingleChannelFile(std::uint64_t cycle_count, std::size_t records, MakeData&& make_data,
                                         std::size_t channel_groups = 1)
{
    Mdf4Builder b;
    std::vector<std::byte> bytes(records);
    for (std::size_t i = 0; i < records; ++i) {
        bytes[i] = static_cast<std::byte>(i);
    }
    const auto data = make_data(b, std::span<const std::byte>(bytes));
    const auto cn = b.Cn({.name = b.Tx("v"), .bitCount = 8});
    std::uint64_t next = 0;
    for (std::size_t g = 1; g < channel_groups; ++g) {
        next = b.Cg({.next = next, .recordId = g + 1, .dataBytes = 1});
    }
    const auto cg = b.Cg({.next = next, .cnFirst = cn, .cycleCount = cycle_count, .dataBytes = 1});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = data})});
    return b.Bytes();
}

mdf::Error ReadError(const std::vector<std::byte>& file_bytes)
{
    const TempFile file(file_bytes);
    const auto f = mdf::File::Open(file.Path());
    try {
        (void)f.FindChannel("v")->ReadRaw();
    } catch (const mdf::Error& e) {
        return e;
    }
    throw std::runtime_error("expected mdf::Error");
}

TEST(DataLayouts, EqualLengthDataListAndEmptyBlocks)
{
    const auto bytes = SingleChannelFile(6, 6, [](Mdf4Builder& b, std::span<const std::byte> data) {
        const auto empty = b.Dt({});
        return b.Dl({b.Dt(data.subspan(0, 3)), empty, b.Dt(data.subspan(3))}, 0, 3);
    });
    const TempFile file(bytes);
    const auto f = mdf::File::Open(file.Path());
    EXPECT_EQ(f.FindChannel("v")->ReadRaw(), (std::vector<double>{0, 1, 2, 3, 4, 5}));
}

TEST(DataLayouts, ChainedDataListsAndNilEntries)
{
    const auto bytes = SingleChannelFile(4, 4, [](Mdf4Builder& b, std::span<const std::byte> data) {
        const auto second = b.Dl({b.Dt(data.subspan(2))});
        return b.Dl({b.Dt(data.subspan(0, 2)), 0}, second);
    });
    const TempFile file(bytes);
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_EQ(f.FindChannel("v")->ReadRaw(), (std::vector<double>{0, 1, 2, 3}));
    EXPECT_EQ(log.Count("NIL data block", mdf::Severity::Warning), 1U);
}

TEST(DataLayouts, MissingRecordsAreReportedAndClipped)
{
    const auto bytes =
        SingleChannelFile(10, 4, [](Mdf4Builder& b, std::span<const std::byte> data) { return b.Dt(data); });
    const TempFile file(bytes);
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_EQ(f.FindChannel("v")->ReadRaw().size(), 4U);
    EXPECT_GE(log.Count("4 of 10 records", mdf::Severity::Warning), 1U);
}

TEST(DataLayouts, NoDataBlock)
{
    const auto bytes =
        SingleChannelFile(0, 0, [](Mdf4Builder&, std::span<const std::byte>) { return std::uint64_t{0}; });
    const TempFile file(bytes);
    EXPECT_TRUE(mdf::File::Open(file.Path()).FindChannel("v")->ReadRaw().empty());
}

TEST(DataLayouts, UnsupportedStorageIsReported)
{
    const auto custom_compression = SingleChannelFile(1, 1, [](Mdf4Builder& b, std::span<const std::byte>) {
        return b.Dz("DT", 254, 0, 1, std::vector<std::byte>(4)); /* custom */
    });
    EXPECT_EQ(ReadError(custom_compression).code(), mdf::errc::UnsupportedFeature);

    const auto unsorted =
        SingleChannelFile(1, 1, [](Mdf4Builder& b, std::span<const std::byte> data) { return b.Dt(data); }, 2);
    EXPECT_EQ(ReadError(unsorted).code(), mdf::errc::FormatError); // unsorted, but without record IDs

    const auto wrong_type =
        SingleChannelFile(1, 1, [](Mdf4Builder& b, std::span<const std::byte>) { return b.Tx("not data"); });
    EXPECT_EQ(ReadError(wrong_type).code(), mdf::errc::InvalidLink);
}

TEST(DataLayouts, ChannelOutsideRecordIsFormatError)
{
    Mdf4Builder b;
    const auto cn = b.Cn({.name = b.Tx("v"), .byteOffset = 2, .bitCount = 16});
    const auto cg = b.Cg({.cnFirst = cn, .cycleCount = 1, .dataBytes = 3});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(std::vector<std::byte>(3))})});
    EXPECT_EQ(ReadError(b.Bytes()).code(), mdf::errc::FormatError);
}

TEST(DataLayouts, RecordIdPrefixIsSkipped)
{
    Mdf4Builder b;
    const std::vector<std::byte> data{std::byte{1}, std::byte{0x11}, std::byte{1}, std::byte{0x22}};
    const auto cn = b.Cn({.name = b.Tx("v"), .bitCount = 8});
    const auto cg = b.Cg({.cnFirst = cn, .recordId = 1, .cycleCount = 2, .dataBytes = 1});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(data), .recordIdSize = 1})});
    const TempFile file(b.Bytes());
    EXPECT_EQ(mdf::File::Open(file.Path()).FindChannel("v")->ReadRaw(), (std::vector<double>{0x11, 0x22}));
}

TEST(Conversion, PublicConvert)
{
    Mdf4Builder b;
    const auto cc = b.Cc({.refs = {b.Tx("low"), b.Tx("high"), b.Tx("?")}, .type = 8, .values = {0, 10, 10, 20}});
    const auto cn = b.Cn({.name = b.Tx("v"), .conversion = cc});
    b.Header({.dgFirst = b.Dg({.cgFirst = b.Cg({.cnFirst = cn})})});
    const TempFile file(b.Bytes());
    const auto f = mdf::File::Open(file.Path());
    const auto conversion = f.FindChannel("v")->Conversion();
    ASSERT_TRUE(conversion);
    EXPECT_EQ(std::get<std::string>(conversion->Convert(10.0)), "high");
    EXPECT_EQ(std::get<std::string>(conversion->Convert(99.0)), "?");
    EXPECT_EQ(std::get<std::string>(conversion->Convert(std::string_view("text"))), "text");
}

} // namespace
