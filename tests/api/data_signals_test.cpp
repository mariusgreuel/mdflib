//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// Milestone 10, data signals: column-oriented storage (LD/DV/DI, GD), remote
// masters, MLSD and VLSC channels, structures and channel arrays (CN/CG/DG
// templates, MDF 3 CD blocks), and the writer's column layout.

#include <mdf/mdf.hpp>

#include "detail/util/endian.hpp"
#include "support/mdf3_builder.hpp"
#include "support/mdf4_builder.hpp"
#include "support/recording_logger.hpp"
#include "support/temp_file.hpp"

#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <filesystem>
#include <cstring>
#include <string>
#include <vector>

namespace {

using mdf::test::Mdf3Builder;
using mdf::test::Mdf4Builder;
using mdf::test::RecordingLogger;
using mdf::test::TempFile;
namespace d = mdf::detail;

template <typename T>
void PutLe(std::vector<std::byte>& out, T v)
{
    const std::size_t pos = out.size();
    out.resize(pos + sizeof(T));
    d::StoreLe<T>(out.data() + pos, v);
}

void PutText(std::vector<std::byte>& out, std::string_view text)
{
    for (const char c : text) {
        out.push_back(static_cast<std::byte>(c));
    }
}

std::span<const std::byte> Part(const std::vector<std::byte>& v, std::size_t first, std::size_t count)
{
    return std::span<const std::byte>(v).subspan(first, count);
}

template <typename F>
void ExpectError(mdf::errc code, F&& f)
{
    try {
        f();
        ADD_FAILURE() << "no error";
    } catch (const mdf::Error& e) {
        EXPECT_EQ(e.code(), code) << e.what();
    }
}

// --- Column-oriented storage ---------------------------------------------------

constexpr std::uint64_t n_col = 10;
constexpr std::uint64_t split = 6; // first block: samples 0..5

double TimeOf(std::uint64_t i)
{
    return 0.5 * static_cast<double>(i);
}

bool InvalidOf(std::uint64_t i)
{
    return i < split && i % 3 == 0; // the second block has no DI block
}

/// Main group: time (float64) in an LD list of two DV blocks with time hints.
/// Column group (remote master): value (uint16, invalidation bit 0) in an LD
/// list with a DI block for the first DV block and a NIL DI link for the second.
std::vector<std::byte> BuildColumns(std::uint64_t value_count = n_col, std::vector<std::uint64_t> hints = {})
{
    std::vector<std::byte> times;
    std::vector<std::byte> values;
    std::vector<std::byte> inval;
    for (std::uint64_t i = 0; i < n_col; ++i) {
        PutLe<double>(times, TimeOf(i));
        PutLe<std::uint16_t>(values, static_cast<std::uint16_t>(100 + i));
        inval.push_back(InvalidOf(i) ? std::byte{1} : std::byte{0});
    }
    if (hints.empty()) {
        hints = {std::bit_cast<std::uint64_t>(TimeOf(0)), std::bit_cast<std::uint64_t>(TimeOf(split))};
    }

    Mdf4Builder b(420);
    const auto ld_time = b.Ld({.data = {b.Dv(Part(times, 0, 8 * split)), b.Dv(Part(times, 8 * split, 8 * (n_col - split)))},
                               .flags = 0x02,
                               .offsets = {0, split},
                               .hints = {hints}});
    const auto ld_value = b.Ld({.data = {b.Dv(Part(values, 0, 2 * split)),
                                         b.Dv(Part(values, 2 * split, 2 * (n_col - split)))},
                                .inval = {b.Di(Part(inval, 0, split)), 0},
                                .offsets = {0, split}});

    const auto time = b.Cn({.name = b.Tx("time"), .type = 2, .syncType = 1, .dataType = 4, .bitCount = 64});
    const auto main_cg = b.Cg({.cnFirst = time, .acqName = b.Tx("columns"), .cycleCount = n_col, .dataBytes = 8});
    const auto value = b.Cn({.name = b.Tx("value"), .bitCount = 16, .flags = 0x02, .invalBitPos = 0});
    const auto value_cg = b.Cg({.cnFirst = value,
                                .master = main_cg,
                                .cycleCount = value_count,
                                .flags = 0x08,
                                .dataBytes = 2,
                                .invalBytes = 1});
    const auto dg_value = b.Dg({.cgFirst = value_cg, .data = ld_value});
    b.Header({.dgFirst = b.Dg({.next = dg_value, .cgFirst = main_cg, .data = ld_time})});
    return b.Bytes();
}

class ColumnStorageIo : public testing::TestWithParam<mdf::IoMode>
{};

INSTANTIATE_TEST_SUITE_P(, ColumnStorageIo, testing::Values(mdf::IoMode::MemoryMapped, mdf::IoMode::Buffered));

TEST_P(ColumnStorageIo, ListDataWithInvalidationAndRemoteMaster)
{
    const TempFile file(BuildColumns());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log, .ioMode = GetParam()});
    const auto main = f.DataGroup(0).ChannelGroup(0);
    const auto group = f.DataGroup(1).ChannelGroup(0);
    EXPECT_TRUE(f.DataGroup(1).IsSorted());
    EXPECT_FALSE(main.MainGroup());
    ASSERT_TRUE(group.MainGroup());
    EXPECT_EQ(group.MainGroup()->Name(), "columns");
    EXPECT_TRUE(*group.MainGroup() == main);
    EXPECT_FALSE(group == main);
    EXPECT_TRUE(f.DataGroup(1) == f.DataGroup(1));
    EXPECT_FALSE(f.DataGroup(0) == f.DataGroup(1));
    ASSERT_TRUE(group.Master());
    EXPECT_EQ(group.Master()->Name(), "time");

    const auto value = *f.FindChannel("value");
    const auto raw = value.ReadRaw();
    const auto invalid = value.ReadInvalid();
    const auto times = main.Master()->ReadPhysical();
    ASSERT_EQ(raw.size(), n_col);
    ASSERT_EQ(invalid.size(), n_col);
    ASSERT_EQ(times.size(), n_col);
    for (std::uint64_t i = 0; i < n_col; ++i) {
        EXPECT_EQ(raw[i], static_cast<double>(100 + i));
        EXPECT_EQ(invalid[i] != 0, InvalidOf(i)) << i;
        EXPECT_EQ(times[i], TimeOf(i));
    }
    const auto part = value.ReadRaw({5, 3}); // crosses the block boundary
    EXPECT_EQ(part, (std::vector<double>{105, 106, 107}));

    // Time ranges use the main group's master (and the LD time hints).
    for (const auto& g : {main, group}) {
        const auto range = g.FindSampleRange(2.0, 3.6);
        EXPECT_EQ(range.first, 4U);
        EXPECT_EQ(range.count, 4U);
        EXPECT_EQ(g.FindSampleRange(-1.0, 0.1).count, 1U);
        EXPECT_EQ(g.FindSampleRange(4.5, 100.0).first, 9U);
        EXPECT_EQ(g.FindSampleRange(100.0, 200.0).first, n_col);
    }

    // A SampleReader combines the channels of the logical group.
    mdf::SampleReader reader(group, {*main.Master(), value}, {}, 3);
    std::uint64_t seen = 0;
    while (reader.Next()) {
        for (std::size_t k = 0; k < reader.ChunkSampleCount(); ++k, ++seen) {
            EXPECT_EQ(reader.Physical(0)[k], TimeOf(seen));
            EXPECT_EQ(reader.Raw(1)[k], static_cast<double>(100 + seen));
            EXPECT_EQ(reader.Invalid(1)[k] != 0, InvalidOf(seen));
        }
    }
    EXPECT_EQ(seen, n_col);
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U) << log.entries.front().message;
}

TEST(ColumnStorage, UnusableHintsAreIgnored)
{
    // Decreasing hints cannot be used for a binary search.
    const TempFile file(BuildColumns(n_col, {std::bit_cast<std::uint64_t>(9.0), std::bit_cast<std::uint64_t>(1.0)}));
    const auto f = mdf::File::Open(file.Path());
    const auto range = f.DataGroup(1).ChannelGroup(0).FindSampleRange(2.0, 3.6);
    EXPECT_EQ(range.first, 4U);
    EXPECT_EQ(range.count, 4U);
}

TEST(ColumnStorage, HintsNarrowTheSearch)
{
    // The hints are trusted: with a (wrong) start value of 100 s for the second
    // block, the search stays in the first block.
    const TempFile file(BuildColumns(n_col, {std::bit_cast<std::uint64_t>(0.0), std::bit_cast<std::uint64_t>(100.0)}));
    const auto f = mdf::File::Open(file.Path());
    const auto range = f.DataGroup(1).ChannelGroup(0).FindSampleRange(2.0, 3.6);
    EXPECT_EQ(range.first, 4U);
    EXPECT_EQ(range.count, 2U);
}

TEST(ColumnStorage, DifferentCycleCountsUseTheMinimum)
{
    const TempFile file(BuildColumns(8));
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_EQ(log.Count("cycle count", mdf::Severity::Warning), 1U);
    EXPECT_EQ(f.FindChannel("value")->ReadRaw().size(), 8U);
    EXPECT_EQ(f.FindChannel("time")->ReadRaw().size(), 8U);
}

/// One group whose data link is `data` (built by `make`), with a uint16 channel.
template <typename Make>
std::vector<std::byte> SingleGroup(std::uint64_t count, std::uint8_t record_id_size, Make make)
{
    Mdf4Builder b(430);
    std::vector<std::byte> values;
    for (std::uint64_t i = 0; i < count; ++i) {
        PutLe<std::uint16_t>(values, static_cast<std::uint16_t>(i));
    }
    const auto data = make(b, values);
    const auto cn = b.Cn({.name = b.Tx("v"), .bitCount = 16});
    const auto cg = b.Cg({.cnFirst = cn, .recordId = record_id_size != 0 ? 1U : 0U, .cycleCount = count, .dataBytes = 2});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = data, .recordIdSize = record_id_size})});
    return b.Bytes();
}

TEST(ColumnStorage, SingleDvBlockAndGuardBlocks)
{
    const TempFile single(SingleGroup(5, 0, [](Mdf4Builder& b, const auto& v) { return b.Dv(v); }));
    EXPECT_EQ(mdf::File::Open(single.Path()).FindChannel("v")->ReadRaw(), (std::vector<double>{0, 1, 2, 3, 4}));

    const TempFile guarded(SingleGroup(5, 0, [](Mdf4Builder& b, const auto& v) { return b.Gd(b.Dt(v), 420); }));
    EXPECT_EQ(mdf::File::Open(guarded.Path()).FindChannel("v")->ReadRaw().size(), 5U);
    const TempFile guarded_ld(SingleGroup(
        5, 0, [](Mdf4Builder& b, const auto& v) { return b.Gd(b.Ld({.data = {b.Dv(v)}, .equalCount = 5}), 430); }));
    EXPECT_EQ(mdf::File::Open(guarded_ld.Path()).FindChannel("v")->ReadRaw().size(), 5U);

    // Data guarded for a newer version is skipped with a warning.
    const TempFile future(SingleGroup(5, 0, [](Mdf4Builder& b, const auto& v) { return b.Gd(b.Dt(v), 440); }));
    RecordingLogger log;
    const auto f = mdf::File::Open(future.Path(), {.logger = &log});
    EXPECT_TRUE(f.FindChannel("v")->ReadRaw().empty());
    EXPECT_EQ(log.Count("guarded", mdf::Severity::Warning), 1U);
}

TEST(ColumnStorage, InvalidListsAreRejected)
{
    // Column data in an unsorted data group.
    const TempFile unsorted(SingleGroup(5, 1, [](Mdf4Builder& b, const auto& v) { return b.Ld({.data = {b.Dv(v)}}); }));
    ExpectError(mdf::errc::FormatError,
                [&] { (void)mdf::File::Open(unsorted.Path()).FindChannel("v")->ReadRaw(); });
    // A DT block in a list of DV blocks.
    const TempFile mixed(SingleGroup(5, 0, [](Mdf4Builder& b, const auto& v) { return b.Ld({.data = {b.Dt(v)}}); }));
    ExpectError(mdf::errc::FormatError, [&] { (void)mdf::File::Open(mixed.Path()).FindChannel("v")->ReadRaw(); });
    // A DV block in a row-oriented data list.
    const TempFile row(SingleGroup(5, 0, [](Mdf4Builder& b, const auto& v) { return b.Dl({b.Dv(v)}); }));
    ExpectError(mdf::errc::FormatError, [&] { (void)mdf::File::Open(row.Path()).FindChannel("v")->ReadRaw(); });
}

TEST(ColumnStorage, RemoteMasterCycleIsAnError)
{
    Mdf4Builder b(420);
    const auto a = b.Cg({.cnFirst = b.Cn({.name = b.Tx("a")}), .master = 0, .cycleCount = 0, .flags = 0x08, .dataBytes = 1});
    const auto c = b.Cg({.cnFirst = b.Cn({.name = b.Tx("c")}), .master = a, .cycleCount = 0, .flags = 0x08, .dataBytes = 1});
    b.SetLink(a, 6, c);
    b.Header({.dgFirst = b.Dg({.next = b.Dg({.cgFirst = c}), .cgFirst = a})});
    const TempFile file(b.Bytes());
    ExpectError(mdf::errc::InvalidLink, [&] { (void)mdf::File::Open(file.Path()); });
}

TEST(ColumnStorage, RemoteMasterToWrongBlockOrBeyondEof)
{
    for (const bool beyond_eof : {false, true}) {
        Mdf4Builder b(420);
        const auto cn = b.Cn({.name = b.Tx("a")});
        const auto cg = b.Cg({.cnFirst = cn, .master = beyond_eof ? 0x100000U : cn, .flags = 0x08, .dataBytes = 1});
        b.Header({.dgFirst = b.Dg({.cgFirst = cg})});
        const TempFile file(b.Bytes());
        ExpectError(mdf::errc::InvalidLink, [&] { (void)mdf::File::Open(file.Path()); });
    }
}

TEST(ColumnStorage, ChainOfListsWithEqualSampleCounts)
{
    // v (uint16, with invalidation bit) in LD(3 + 3 samples) -> LD(4 samples), no ld_inval_data.
    std::vector<std::byte> values;
    for (std::uint16_t i = 0; i < 10; ++i) {
        PutLe<std::uint16_t>(values, i);
    }
    Mdf4Builder b(420);
    const auto ld2 = b.Ld({.data = {b.Dv(Part(values, 12, 8))}, .equalCount = 4});
    const auto ld1 = b.Ld({.next = ld2, .data = {b.Dv(Part(values, 0, 6)), b.Dv(Part(values, 6, 6))}, .equalCount = 3});
    const auto cn = b.Cn({.name = b.Tx("v"), .bitCount = 16, .flags = 0x02});
    const auto cg = b.Cg({.cnFirst = cn, .cycleCount = 10, .dataBytes = 2, .invalBytes = 1});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = ld1})});
    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    const auto v = *f.FindChannel("v");
    EXPECT_EQ(v.ReadRaw({2, 6}), (std::vector<double>{2, 3, 4, 5, 6, 7}));
    EXPECT_EQ(v.ReadInvalid(), std::vector<std::uint8_t>(10, 0));
    mdf::SampleReader reader(v.Group(), {v}, {}, 4);
    std::vector<double> streamed;
    while (reader.Next()) {
        streamed.insert(streamed.end(), reader.Raw(0).begin(), reader.Raw(0).end());
    }
    EXPECT_EQ(streamed, v.ReadRaw());
    EXPECT_EQ(streamed.size(), 10U);
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
}

TEST(ColumnStorage, NilEntryIsAnErrorAndPartialRecordsAreClipped)
{
    const TempFile nil(SingleGroup(5, 0, [](Mdf4Builder& b, const auto& v) { return b.Ld({.data = {b.Dv(v), 0}}); }));
    ExpectError(mdf::errc::FormatError, [&] { (void)mdf::File::Open(nil.Path()).FindChannel("v")->ReadRaw(); });

    const TempFile partial(SingleGroup(5, 0, [](Mdf4Builder& b, const auto& v) {
        return b.Ld({.data = {b.Dv(Part(v, 0, 5)), b.Dv(Part(v, 6, 4))}, .offsets = {0, 2}});
    }));
    RecordingLogger log;
    const auto f = mdf::File::Open(partial.Path(), {.logger = &log});
    EXPECT_EQ(f.FindChannel("v")->ReadRaw(), (std::vector<double>{0, 1, 3, 4}));
    EXPECT_EQ(log.Count("not a multiple", mdf::Severity::Warning), 1U);
}

// --- MLSD and VLSC -------------------------------------------------------------

TEST(SizedChannels, MaximumLengthEncodingsAndConvertedSize)
{
    // Record: size (uint8, phys = 0.5 raw + 0.4, rounded), then 3 MLSD fields of 6 bytes each.
    struct Field
    {
        std::uint8_t dataType;
        std::vector<std::byte> bytes; // 6 bytes
    };
    const auto bytes = [](std::initializer_list<int> v) {
        std::vector<std::byte> out;
        for (const int x : v) {
            out.push_back(static_cast<std::byte>(x));
        }
        return out;
    };
    const Field latin1{6, bytes({0xE9, 't', 0xE9, '!', 'x', 'x'})};
    const Field utf16{8, bytes({'a', 0, 0xAC, 0x20, '!', 0})};
    const Field raw{10, bytes({1, 2, 3, 4, 5, 6})};
    std::vector<std::byte> records;
    for (const int size_raw : {0, 3, 7, 11}) { // phys 0.4 -> 0, 1.9 -> 2, 3.9 -> 4, 5.9 -> 6
        records.push_back(static_cast<std::byte>(size_raw));
        for (const auto* field : {&latin1, &utf16, &raw}) {
            records.insert(records.end(), field->bytes.begin(), field->bytes.end());
        }
    }
    Mdf4Builder b(420);
    const auto cc = b.Cc({.type = 1, .values = {0.4, 0.5}});
    const auto size = b.Cn({.name = b.Tx("size"), .conversion = cc, .bitCount = 8});
    std::uint64_t next = size;
    const char* names[] = {"latin1", "utf16", "raw"};
    for (int k = 2; k >= 0; --k) {
        const Field& field = k == 0 ? latin1 : k == 1 ? utf16 : raw;
        next = b.Cn({.next = next, .name = b.Tx(names[k]), .data = size, .type = 5, .dataType = field.dataType,
                     .byteOffset = static_cast<std::uint32_t>(1 + 6 * k), .bitCount = 48});
    }
    const auto cg = b.Cg({.cnFirst = next, .cycleCount = 4, .dataBytes = 19});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(records)})});
    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_EQ(f.FindChannel("latin1")->ReadText(),
              (std::vector<std::string>{"", "\xC3\xA9t", "\xC3\xA9t\xC3\xA9!", "\xC3\xA9t\xC3\xA9!xx"}));
    EXPECT_EQ(f.FindChannel("utf16")->ReadText(),
              (std::vector<std::string>{"", "a", "a\xE2\x82\xAC", "a\xE2\x82\xAC!"}));
    const auto raw_values = f.FindChannel("raw")->ReadBytes();
    ASSERT_EQ(raw_values.size(), 4U);
    EXPECT_TRUE(raw_values[0].empty());
    EXPECT_EQ(raw_values[2], bytes({1, 2, 3, 4}));
    EXPECT_EQ(raw_values[3], raw.bytes);
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
}

TEST(SizedChannels, MaximumLengthSizeInAnotherGroupOfTheLogicalGroup)
{
    // Main group: time (float64), size (uint8). Column group: text (MLSD, 4 bytes).
    std::vector<std::byte> main_records;
    std::vector<std::byte> text_records;
    const std::vector<std::string> texts{"ab", "", "wxyz"};
    for (std::size_t i = 0; i < texts.size(); ++i) {
        PutLe<double>(main_records, static_cast<double>(i));
        main_records.push_back(static_cast<std::byte>(texts[i].size()));
        PutText(text_records, texts[i] + std::string(4 - texts[i].size(), '-'));
    }
    Mdf4Builder b(420);
    const auto size = b.Cn({.name = b.Tx("size"), .byteOffset = 8, .bitCount = 8});
    const auto time = b.Cn({.next = size, .name = b.Tx("time"), .type = 2, .syncType = 1, .dataType = 4,
                            .bitCount = 64});
    const auto main_cg = b.Cg({.cnFirst = time, .cycleCount = 3, .dataBytes = 9});
    const auto text = b.Cn({.name = b.Tx("text"), .data = size, .type = 5, .dataType = 7, .bitCount = 32});
    const auto text_cg = b.Cg({.cnFirst = text, .master = main_cg, .cycleCount = 3, .flags = 0x08, .dataBytes = 4});
    const auto dg2 = b.Dg({.cgFirst = text_cg, .data = b.Dv(text_records)});
    b.Header({.dgFirst = b.Dg({.next = dg2, .cgFirst = main_cg, .data = b.Dt(main_records)})});
    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_EQ(f.FindChannel("text")->ReadText(), texts);
    EXPECT_EQ(f.FindChannel("text")->ReadText({2, 1}), (std::vector<std::string>{"wxyz"}));
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
}

TEST(SizedChannels, VariableLengthFromDataListAndOutOfRange)
{
    // VD data split over two VD blocks in a DL; the last record points beyond the data.
    const std::string all = "abcdefghij";
    std::vector<std::byte> vd;
    PutText(vd, all);
    std::vector<std::byte> records;
    for (const auto& [offset, size] : {std::pair{0, 3}, std::pair{3, 5}, std::pair{8, 2}, std::pair{9, 4}}) {
        PutLe<std::uint64_t>(records, static_cast<std::uint64_t>(offset));
        PutLe<std::uint32_t>(records, static_cast<std::uint32_t>(size));
    }
    Mdf4Builder b(430);
    const auto dl = b.Dl({b.Vd(Part(vd, 0, 4)), b.Vd(Part(vd, 4, 6))}, 0, {}, {0, 4});
    const auto size = b.Cn({.name = b.Tx("size"), .byteOffset = 8, .bitCount = 32});
    const auto text = b.Cn({.next = size, .name = b.Tx("text"), .data = dl, .extraLinks = {size}, .type = 7,
                            .dataType = 7, .bitCount = 64});
    const auto cg = b.Cg({.cnFirst = text, .cycleCount = 4, .dataBytes = 12});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(records)})});
    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_EQ(f.FindChannel("text")->ReadText(), (std::vector<std::string>{"abc", "defgh", "ij", ""}));
    EXPECT_EQ(log.Count("outside the variable length data", mdf::Severity::Warning), 1U);
}

TEST(SizedChannels, MaximumLengthSignalData)
{
    const std::vector<std::string> texts{"a", "hello", "12345678", ""};
    std::vector<std::byte> records;
    for (const auto& t : texts) {
        records.push_back(static_cast<std::byte>(t.size()));
        std::string padded = t + std::string(8 - t.size(), 'x'); // bytes past the size are garbage
        PutText(records, padded);
    }
    records.push_back(std::byte{9}); // size exceeds the reserved 8 bytes: clipped
    PutText(records, "abcdefgh");

    Mdf4Builder b(420);
    const auto size = b.Cn({.name = b.Tx("len"), .bitCount = 8});
    const auto text = b.Cn({.next = size, .name = b.Tx("text"), .data = size, .type = 5, .dataType = 7,
                            .byteOffset = 1, .bitCount = 64});
    const auto cg = b.Cg({.cnFirst = text, .cycleCount = 5, .dataBytes = 9});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(records)})});
    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    const auto ch = *f.FindChannel("text");
    EXPECT_EQ(ch.Type(), mdf::ChannelType::MaximumLength);
    ASSERT_TRUE(ch.SizeChannel());
    EXPECT_EQ(ch.SizeChannel()->Name(), "len");
    EXPECT_EQ(ch.ReadText(), (std::vector<std::string>{"a", "hello", "12345678", "", "abcdefgh"}));
    EXPECT_EQ(log.Count("clipped", mdf::Severity::Warning), 1U);
}

TEST(SizedChannels, VariableLengthWithSizeChannelInVdBlock)
{
    const std::vector<std::string> texts{"abc", "hello", "", "xyz"};
    std::vector<std::byte> vd;
    std::vector<std::byte> records;
    for (const auto& t : texts) {
        PutLe<std::uint64_t>(records, vd.size());
        PutLe<std::uint32_t>(records, static_cast<std::uint32_t>(t.size()));
        PutText(vd, t);
    }
    Mdf4Builder b(430);
    const auto size = b.Cn({.name = b.Tx("size"), .byteOffset = 8, .bitCount = 32});
    const auto text = b.Cn({.next = size, .name = b.Tx("text"), .data = b.Vd(vd), .extraLinks = {size}, .type = 7,
                            .dataType = 7, .bitCount = 64});
    const auto cg = b.Cg({.cnFirst = text, .cycleCount = texts.size(), .dataBytes = 12});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(records)})});
    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    const auto ch = *f.FindChannel("text");
    EXPECT_EQ(ch.SizeChannel()->Name(), "size");
    EXPECT_EQ(ch.ReadText(), texts);
    EXPECT_EQ(ch.ReadText({1, 2}), (std::vector<std::string>{"hello", ""}));
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
}

/// Unsorted data group: main group (record ID 1) with a VLSC channel whose
/// values are in a VLSC channel group (record ID 2). `unfinalized`: the file is
/// marked unfinalized with id_unfin_flags bits 7 and 8.
std::vector<std::byte> BuildVlscGroup(bool unfinalized)
{
    const std::vector<std::string> texts{"one", "", "three", "four"};
    std::vector<std::byte> data;
    std::uint64_t total = 0;
    for (const auto& t : texts) {
        data.push_back(std::byte{1});
        PutLe<std::uint64_t>(data, total);
        PutLe<std::uint32_t>(data, static_cast<std::uint32_t>(t.size()));
        data.push_back(std::byte{2});
        PutLe<std::uint32_t>(data, static_cast<std::uint32_t>(t.size()));
        PutText(data, t);
        total += t.size();
    }
    Mdf4Builder b(430, unfinalized ? "UnFinMF " : "MDF     ");
    if (unfinalized) {
        b.Raw()[60] = std::byte{0x80};
        b.Raw()[61] = std::byte{0x01};
    }
    const auto vl = b.Cg({.recordId = 2, .cycleCount = texts.size(), .flags = 0x20,
                          .dataBytes = static_cast<std::uint32_t>(total)});
    const auto size = b.Cn({.name = b.Tx("size"), .byteOffset = 8, .bitCount = 32});
    const auto text = b.Cn({.next = size, .name = b.Tx("text"), .data = vl, .extraLinks = {size}, .type = 7,
                            .dataType = 7, .bitCount = 64});
    const auto cg = b.Cg({.next = vl, .cnFirst = text, .recordId = 1, .cycleCount = texts.size(), .dataBytes = 12});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(data), .recordIdSize = 1})});
    return b.Bytes();
}

TEST(SizedChannels, VariableLengthWithSizeChannelInVlscGroup)
{
    for (const bool unfinalized : {false, true}) {
        const TempFile file(BuildVlscGroup(unfinalized));
        RecordingLogger log;
        const auto f = mdf::File::Open(file.Path(), {.logger = &log});
        EXPECT_EQ(f.IsFinalized(), !unfinalized);
        EXPECT_EQ(f.FindChannel("text")->ReadText(), (std::vector<std::string>{"one", "", "three", "four"}));
        EXPECT_EQ(log.Count("not finalized", mdf::Severity::Warning), unfinalized ? 1U : 0U);
    }
}

// --- Structures and arrays -------------------------------------------------------

TEST(Compositions, Structure)
{
    std::vector<std::byte> records;
    for (std::uint16_t i = 0; i < 3; ++i) {
        PutLe<std::uint16_t>(records, i);
        PutLe<std::uint16_t>(records, static_cast<std::uint16_t>(10 * i));
    }
    Mdf4Builder b(420);
    const auto member_b = b.Cn({.name = b.Tx("s.b"), .byteOffset = 2, .bitCount = 16});
    const auto member_a = b.Cn({.next = member_b, .name = b.Tx("s.a"), .bitCount = 16});
    const auto s = b.Cn({.composition = member_a, .name = b.Tx("s"), .dataType = 10, .bitCount = 32});
    const auto cg = b.Cg({.cnFirst = s, .cycleCount = 3, .dataBytes = 4});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(records)})});
    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    const auto group = f.DataGroup(0).ChannelGroup(0);
    ASSERT_EQ(group.ChannelCount(), 3U); // flat list: parent first, then its members
    const auto parent = group.Channel(0);
    const auto members = parent.Members();
    ASSERT_EQ(members.size(), 2U);
    EXPECT_EQ(members[1].Name(), "s.b");
    EXPECT_EQ(members[1].Parent()->Name(), "s");
    EXPECT_FALSE(parent.Parent());
    EXPECT_FALSE(parent.Array());
    EXPECT_EQ(members[1].ReadRaw(), (std::vector<double>{0, 10, 20}));
    EXPECT_EQ(parent.ReadBytes()[1].size(), 4U);
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
}

TEST(Compositions, SpecExampleCompactStructure)
{
    // Spec 6.18.1, figure 18: t (UINT32), S (24-bit byte array at byte 4) with M1 (UINT16 at
    // byte 4) and M2 (UINT8 at byte 6); invalidation bits 0 (S), 1 (M1), 2 (M2).
    std::vector<std::byte> records;
    for (std::uint32_t r = 0; r < 3; ++r) {
        PutLe<std::uint32_t>(records, 10 * r);
        PutLe<std::uint16_t>(records, static_cast<std::uint16_t>(1000 + r));
        records.push_back(static_cast<std::byte>(200 + r));
        records.push_back(static_cast<std::byte>(r == 1 ? 0x04 : 0x00)); // M2 invalid in record 1
    }
    Mdf4Builder b(420);
    const auto m2 = b.Cn({.name = b.Tx("M2"), .byteOffset = 6, .bitCount = 8, .flags = 0x02, .invalBitPos = 2});
    const auto m1 = b.Cn({.next = m2, .name = b.Tx("M1"), .byteOffset = 4, .bitCount = 16, .flags = 0x02,
                          .invalBitPos = 1});
    const auto s = b.Cn({.composition = m1, .name = b.Tx("S"), .dataType = 10, .byteOffset = 4, .bitCount = 24,
                         .flags = 0x02, .invalBitPos = 0});
    const auto t = b.Cn({.next = s, .name = b.Tx("t"), .type = 2, .syncType = 1, .bitCount = 32});
    const auto cg = b.Cg({.cnFirst = t, .cycleCount = 3, .dataBytes = 7, .invalBytes = 1});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(records)})});
    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    const auto group = f.DataGroup(0).ChannelGroup(0);
    ASSERT_EQ(group.ChannelCount(), 4U);
    const auto members = f.FindChannel("S")->Members();
    ASSERT_EQ(members.size(), 2U);
    EXPECT_EQ(members[0].Name(), "M1");
    EXPECT_EQ(members[0].ReadRaw(), (std::vector<double>{1000, 1001, 1002}));
    EXPECT_EQ(members[1].ReadRaw(), (std::vector<double>{200, 201, 202}));
    EXPECT_EQ(members[1].ReadInvalid(), (std::vector<std::uint8_t>{0, 1, 0}));
    EXPECT_EQ(f.FindChannel("S")->ReadInvalid(), (std::vector<std::uint8_t>{0, 0, 0}));
    EXPECT_EQ(group.Master()->Name(), "t");
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
}

TEST(Compositions, BitFieldAndNestedStructures)
{
    // Spec 6.18.1 style: a 24-bit structure "s" with two 12-bit members; s.inner is a
    // nested structure (16 bits at byte 3) with members x (byte 3) and y (byte 4).
    std::vector<std::byte> records;
    for (std::uint32_t r = 0; r < 3; ++r) {
        const std::uint32_t lo = 0x100 + r;
        const std::uint32_t hi = 0xA00 + r;
        const std::uint32_t packed = lo | (hi << 12U);
        records.push_back(static_cast<std::byte>(packed & 0xFFU));
        records.push_back(static_cast<std::byte>((packed >> 8U) & 0xFFU));
        records.push_back(static_cast<std::byte>((packed >> 16U) & 0xFFU));
        records.push_back(static_cast<std::byte>(r));
        records.push_back(static_cast<std::byte>(50 + r));
    }
    Mdf4Builder b(420);
    const auto y = b.Cn({.name = b.Tx("y"), .byteOffset = 4, .bitCount = 8});
    const auto x = b.Cn({.next = y, .name = b.Tx("x"), .byteOffset = 3, .bitCount = 8});
    const auto inner = b.Cn({.composition = x, .name = b.Tx("inner"), .dataType = 10, .byteOffset = 3, .bitCount = 16});
    const auto high = b.Cn({.next = inner, .name = b.Tx("high"), .bitOffset = 4, .byteOffset = 1, .bitCount = 12});
    const auto low = b.Cn({.next = high, .name = b.Tx("low"), .bitCount = 12});
    const auto s = b.Cn({.composition = low, .name = b.Tx("s"), .dataType = 10, .bitCount = 40});
    const auto cg = b.Cg({.cnFirst = s, .cycleCount = 3, .dataBytes = 5});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(records)})});
    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    const auto members = f.FindChannel("s")->Members();
    ASSERT_EQ(members.size(), 3U);
    EXPECT_EQ(members[0].ReadRaw(), (std::vector<double>{0x100, 0x101, 0x102}));
    EXPECT_EQ(members[1].ReadRaw(), (std::vector<double>{0xA00, 0xA01, 0xA02}));
    const auto nested = members[2].Members();
    ASSERT_EQ(nested.size(), 2U);
    EXPECT_EQ(nested[1].Parent()->Parent()->Name(), "s");
    EXPECT_EQ(nested[1].ReadRaw(), (std::vector<double>{50, 51, 52}));
    EXPECT_EQ(f.DataGroup(0).ChannelGroup(0).ChannelCount(), 6U);
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
}

TEST(Compositions, ElementInvalidationBits)
{
    // a[4] of uint8, invalidation bit of element k: 1 + k (ca_inval_bit_base 1).
    // Record r: element k = 10 r + k, invalid if k == r.
    std::vector<std::byte> records;
    for (std::uint8_t r = 0; r < 4; ++r) {
        for (std::uint8_t k = 0; k < 4; ++k) {
            records.push_back(static_cast<std::byte>(10 * r + k));
        }
        records.push_back(static_cast<std::byte>(1U << (1U + r)));
    }
    Mdf4Builder b(420);
    const auto ca = b.Ca({.byteBase = 1, .bitBase = 1, .dims = {4}});
    const auto a = b.Cn({.composition = ca, .name = b.Tx("a"), .bitCount = 8, .flags = 0x02, .invalBitPos = 1});
    const auto cg = b.Cg({.cnFirst = a, .cycleCount = 4, .dataBytes = 4, .invalBytes = 1});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(records)})});
    const TempFile file(b.Bytes());
    const auto f = mdf::File::Open(file.Path());
    const auto ch = *f.FindChannel("a");
    for (std::uint64_t k = 0; k < 4; ++k) {
        const auto element = ch.Element(k);
        EXPECT_EQ(element.InvalidationBitPosition(), 1 + k);
        const auto invalid = element.ReadInvalid();
        for (std::uint64_t r = 0; r < 4; ++r) {
            EXPECT_EQ(invalid[r] != 0, k == r) << k << r;
        }
        EXPECT_EQ(element.ReadRaw()[3], static_cast<double>(30 + k));
    }
}

/// CN template array m[2][3] of uint16 (byte base 2); value of element (i, j)
/// in record r: 10 r + 3 i + j. `inverse`: column-major layout.
std::vector<std::byte> BuildCnTemplate(bool inverse)
{
    constexpr std::uint64_t records = 4;
    std::vector<std::byte> data(records * 12);
    for (std::uint64_t r = 0; r < records; ++r) {
        for (std::uint64_t i = 0; i < 2; ++i) {
            for (std::uint64_t j = 0; j < 3; ++j) {
                const std::uint64_t pos = inverse ? 2 * i + 4 * j : 6 * i + 2 * j;
                d::StoreLe<std::uint16_t>(data.data() + r * 12 + pos, static_cast<std::uint16_t>(10 * r + 3 * i + j));
            }
        }
    }
    Mdf4Builder b(420);
    const auto cc = b.Cc({.type = 1, .values = {100.0, 2.0}});
    const auto ca = b.Ca({.links = {cc, 0},
                          .flags = 0x10U | 0x20U | (inverse ? 0x40U : 0x00U),
                          .byteBase = 2,
                          .dims = {2, 3},
                          .axisValues = {0, 1, 10, 20, 30}});
    const auto plain = b.Cn({.name = b.Tx("plain"), .byteOffset = 12, .bitCount = 8});
    const auto m = b.Cn({.next = plain, .composition = ca, .name = b.Tx("m"), .bitCount = 16});
    const auto cg = b.Cg({.cnFirst = m, .cycleCount = records, .dataBytes = 13});
    std::vector<std::byte> padded;
    for (std::uint64_t r = 0; r < records; ++r) {
        padded.insert(padded.end(), data.begin() + static_cast<std::ptrdiff_t>(r * 12),
                      data.begin() + static_cast<std::ptrdiff_t>(r * 12 + 12));
        padded.push_back(std::byte{0});
    }
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(padded)})});
    return b.Bytes();
}

TEST(Compositions, CnTemplateArray)
{
    for (const bool inverse : {false, true}) {
        const TempFile file(BuildCnTemplate(inverse));
        RecordingLogger log;
        const auto f = mdf::File::Open(file.Path(), {.logger = &log});
        const auto m = *f.FindChannel("m");
        const auto info = m.Array();
        ASSERT_TRUE(info);
        EXPECT_EQ(info->storage, mdf::ArrayStorage::CnTemplate);
        EXPECT_EQ(info->dimensions, (std::vector<std::uint64_t>{2, 3}));
        ASSERT_EQ(info->fixedAxes.size(), 2U);
        EXPECT_EQ(info->fixedAxes[0], (std::vector<double>{100, 102}));
        EXPECT_EQ(info->fixedAxes[1], (std::vector<double>{10, 20, 30}));
        EXPECT_EQ(m.ElementCount(), 6U);
        EXPECT_EQ(m.ReadRaw(), (std::vector<double>{0, 10, 20, 30})); // the channel is element 0

        for (std::uint64_t i = 0; i < 2; ++i) {
            for (std::uint64_t j = 0; j < 3; ++j) {
                const std::uint64_t indices[] = {i, j};
                const auto element = m.Element(indices);
                EXPECT_EQ(element.ElementIndex(), 3 * i + j);
                EXPECT_EQ(element.ByteOffset(), inverse ? 2 * i + 4 * j : 6 * i + 2 * j);
                const auto values = element.ReadRaw();
                ASSERT_EQ(values.size(), 4U);
                for (std::uint64_t r = 0; r < 4; ++r) {
                    EXPECT_EQ(values[r], static_cast<double>(10 * r + 3 * i + j)) << inverse << i << j;
                }
            }
        }
        EXPECT_EQ(m.Element(4).ReadRaw({2, 1}), (std::vector<double>{24}));
        mdf::SampleReader reader(m.Group(), {m.Element(5), m.Element(1)});
        ASSERT_TRUE(reader.Next());
        EXPECT_EQ(reader.Raw(0)[3], 35.0);
        EXPECT_EQ(reader.Raw(1)[3], 31.0);

        ExpectError(mdf::errc::OutOfRange, [&] { (void)m.Element(6); });
        ExpectError(mdf::errc::InvalidArgument, [&] { (void)m.Element(1).Element(0); });
        ExpectError(mdf::errc::InvalidArgument, [&] { (void)f.FindChannel("plain")->Element(0); });
        const std::uint64_t bad[] = {2, 0};
        ExpectError(mdf::errc::OutOfRange, [&] { (void)m.Element(bad); });
        EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
    }
}

TEST(Compositions, ArrayOfStructures)
{
    // s[3] of {uint16 a; uint16 b}; record r: a = 100 k + r, b = 1000 + 100 k + r.
    std::vector<std::byte> records;
    for (std::uint16_t r = 0; r < 2; ++r) {
        for (std::uint16_t k = 0; k < 3; ++k) {
            PutLe<std::uint16_t>(records, static_cast<std::uint16_t>(100 * k + r));
            PutLe<std::uint16_t>(records, static_cast<std::uint16_t>(1000 + 100 * k + r));
        }
    }
    Mdf4Builder b(420);
    const auto member_b = b.Cn({.name = b.Tx("b"), .byteOffset = 2, .bitCount = 16});
    const auto member_a = b.Cn({.next = member_b, .name = b.Tx("a"), .bitCount = 16});
    const auto ca = b.Ca({.composition = member_a, .byteBase = 4, .dims = {3}});
    const auto s = b.Cn({.composition = ca, .name = b.Tx("s"), .dataType = 10, .bitCount = 32});
    const auto cg = b.Cg({.cnFirst = s, .cycleCount = 2, .dataBytes = 12});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(records)})});
    const TempFile file(b.Bytes());
    const auto f = mdf::File::Open(file.Path());
    const auto s_ch = *f.FindChannel("s");
    EXPECT_EQ(s_ch.ElementCount(), 3U);
    const auto members = s_ch.Element(2).Members();
    ASSERT_EQ(members.size(), 2U);
    EXPECT_EQ(members[1].ElementIndex(), 2U);
    EXPECT_EQ(members[1].ReadRaw(), (std::vector<double>{1200, 1201}));
    EXPECT_EQ(members[0].Parent()->ElementIndex(), 2U);
    const auto a = *f.FindChannel("a");
    EXPECT_EQ(a.ElementCount(), 3U);
    EXPECT_EQ(a.Element(1).ReadRaw(), (std::vector<double>{100, 101}));
    EXPECT_TRUE(a.Element(1) == a.Element(1));
    EXPECT_FALSE(a.Element(1) == a.Element(2));
    EXPECT_FALSE(a.Element(1) == a);
    EXPECT_TRUE(*members[0].Parent() == s_ch.Element(2));
    EXPECT_TRUE(members[0].Group() == s_ch.Group());
}

TEST(Compositions, CgTemplateArray)
{
    // x[3]: element k in records with ID 1 + k, cycle counts 4, 3, 2.
    const std::uint64_t counts[] = {4, 3, 2};
    std::vector<std::byte> data;
    for (std::uint64_t i = 0; i < 4; ++i) {
        for (std::uint64_t k = 0; k < 3; ++k) {
            if (i < counts[k]) {
                data.push_back(static_cast<std::byte>(1 + k));
                PutLe<std::uint16_t>(data, static_cast<std::uint16_t>(100 * k + i));
            }
        }
    }
    Mdf4Builder b(420);
    const auto ca = b.Ca({.storage = 1, .dims = {3}, .cycleCounts = {4, 3, 2}});
    const auto x = b.Cn({.composition = ca, .name = b.Tx("x"), .bitCount = 16});
    const auto cg = b.Cg({.cnFirst = x, .recordId = 1, .cycleCount = 4, .dataBytes = 2});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(data), .recordIdSize = 1})});
    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_FALSE(f.DataGroup(0).IsSorted());
    const auto ch = *f.FindChannel("x");
    EXPECT_EQ(ch.Array()->storage, mdf::ArrayStorage::CgTemplate);
    EXPECT_EQ(ch.ReadRaw(), (std::vector<double>{0, 1, 2, 3}));
    EXPECT_EQ(ch.Element(1).ReadRaw(), (std::vector<double>{100, 101, 102}));
    EXPECT_EQ(ch.Element(2).ReadRaw(), (std::vector<double>{200, 201}));
    EXPECT_EQ(ch.Element(2).AvailableSampleCount(), 2U);
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
}

TEST(Compositions, DgTemplateArray)
{
    std::vector<std::byte> first;
    std::vector<std::byte> second;
    for (std::uint16_t i = 0; i < 4; ++i) {
        PutLe<std::uint16_t>(first, i);
    }
    for (std::uint16_t i = 0; i < 3; ++i) {
        PutLe<std::uint16_t>(second, static_cast<std::uint16_t>(50 + i));
    }
    Mdf4Builder b(420);
    const auto dt0 = b.Dt(first);
    const auto dt1 = b.Dt(second);
    const auto ca = b.Ca({.links = {dt0, dt1}, .storage = 2, .dims = {2}, .cycleCounts = {4, 3}});
    const auto x = b.Cn({.composition = ca, .name = b.Tx("x"), .bitCount = 16});
    const auto cg = b.Cg({.cnFirst = x, .cycleCount = 4, .dataBytes = 2});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = dt0})});
    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    const auto ch = *f.FindChannel("x");
    EXPECT_EQ(ch.ReadRaw(), (std::vector<double>{0, 1, 2, 3}));
    EXPECT_EQ(ch.Element(1).ReadRaw(), (std::vector<double>{50, 51, 52}));
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
}

TEST(Compositions, Mdf3ChannelDependency)
{
    Mdf3Builder b;
    const auto cn_b = b.Cn({.shortName = "b", .startOffset = 8, .bitCount = 8});
    const auto cn_a = b.Cn({.next = cn_b, .shortName = "a", .startOffset = 0, .bitCount = 8});
    std::vector<std::byte> cd_data;
    for (const std::uint16_t v : {std::uint16_t{0}, std::uint16_t{2}}) {
        PutLe<std::uint16_t>(cd_data, v);
    }
    for (const auto cn : {cn_a, cn_b}) {
        PutLe<std::uint32_t>(cd_data, 0);
        PutLe<std::uint32_t>(cd_data, 0);
        PutLe<std::uint32_t>(cd_data, cn);
    }
    cd_data[0] = std::byte{1}; // linear dependency
    const auto cd = b.Block("CD", cd_data);
    const auto comp = b.Cn({.next = cn_a, .dependency = cd, .shortName = "comp", .startOffset = 16, .bitCount = 8});
    const auto cg = b.Cg({.cnFirst = comp, .cnCount = 3, .recordSize = 3, .records = 2});
    const std::byte records[] = {std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}, std::byte{5}, std::byte{6}};
    const auto dg = b.Dg({.cgFirst = cg, .data = b.Raw(records)});
    b.SetU32(cd + 8, dg);
    b.SetU32(cd + 12, cg);
    b.SetU32(cd + 20, dg);
    b.SetU32(cd + 24, cg);
    b.Header({.dgFirst = dg, .dgCount = 1});
    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    const auto ch = *f.FindChannel("comp");
    ASSERT_TRUE(ch.Array());
    EXPECT_EQ(ch.Array()->storage, mdf::ArrayStorage::ChannelReferences);
    EXPECT_EQ(ch.ElementCount(), 2U);
    EXPECT_EQ(ch.Element(1).Name(), "b");
    EXPECT_FALSE(ch.Element(1).ElementIndex());
    EXPECT_EQ(ch.Element(1).ReadRaw(), (std::vector<double>{2, 5}));
    ExpectError(mdf::errc::OutOfRange, [&] { (void)ch.Element(2); });
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
}

// --- Writer column layout ----------------------------------------------------------

struct Written
{
    std::vector<double> time, counter, sine;
    std::vector<std::uint8_t> invalid;
    std::vector<std::string> text;
};

void WriteSample(const std::filesystem::path& path, const mdf::WriterOptions& options, std::uint64_t n)
{
    auto writer = mdf::Writer::Create(path, options);
    auto group = writer.AddChannelGroup("g", "comment");
    const auto t = group.AddChannel(mdf::ChannelSpec::Time());
    const auto counter = group.AddChannel(mdf::ChannelSpec::Numeric("counter", mdf::DataType::UnsignedLe, 32));
    auto sine_spec = mdf::ChannelSpec::Numeric("sine", mdf::DataType::SignedLe, 16);
    sine_spec.hasInvalidationBit = true;
    const auto sine = group.AddChannel(sine_spec);
    const auto text = group.AddChannel(mdf::ChannelSpec::Text("text"));
    for (std::uint64_t i = 0; i < n; ++i) {
        group.SetValue(t, 0.001 * static_cast<double>(i));
        group.SetUnsigned(counter, i * 3);
        group.SetValue(sine, std::round(1000.0 * std::sin(0.01 * static_cast<double>(i))));
        group.SetInvalid(sine, i % 7 == 0);
        group.SetText(text, "s" + std::to_string(i % 11));
        group.AppendRecord();
    }
    writer.Finalize();
}

Written ReadSample(const mdf::File& f)
{
    Written w;
    w.time = f.FindChannel("time")->ReadPhysical();
    w.counter = f.FindChannel("counter")->ReadRaw();
    w.sine = f.FindChannel("sine")->ReadRaw();
    w.invalid = f.FindChannel("sine")->ReadInvalid();
    w.text = f.FindChannel("text")->ReadText();
    return w;
}

TEST(ColumnWriter, RoundTripMatchesRowLayout)
{
    constexpr std::uint64_t n = 5000;
    const TempFile rows(".mf4");
    WriteSample(rows.Path(), {.version = mdf::Version{420}}, n);
    const auto expected = ReadSample(mdf::File::Open(rows.Path()));
    ASSERT_EQ(expected.time.size(), n);

    using mdf::CompressionAlgorithm;
    for (const auto& [version, algorithm] : {std::pair{420, CompressionAlgorithm::None},
                                             std::pair{420, CompressionAlgorithm::Deflate},
                                             std::pair{430, CompressionAlgorithm::Zstd},
                                             std::pair{430, CompressionAlgorithm::None}}) {
        const TempFile columns(".mf4");
        WriteSample(columns.Path(),
                    {.version = mdf::Version{static_cast<std::uint16_t>(version)},
                     .compression = {.algorithm = algorithm},
                     .blockSize = 4096,
                     .layout = mdf::DataLayout::Column},
                    n);
        RecordingLogger log;
        const auto f = mdf::File::Open(columns.Path(), {.logger = &log});
        EXPECT_EQ(f.DataGroupCount(), 4U); // time; counter; sine; text
        const auto actual = ReadSample(f);
        EXPECT_EQ(actual.time, expected.time);
        EXPECT_EQ(actual.counter, expected.counter);
        EXPECT_EQ(actual.sine, expected.sine);
        EXPECT_EQ(actual.invalid, expected.invalid);
        EXPECT_EQ(actual.text, expected.text);

        const auto sine_group = f.FindChannel("sine")->Group();
        ASSERT_TRUE(sine_group.MainGroup());
        EXPECT_EQ(sine_group.Name(), "g");
        EXPECT_EQ(sine_group.Master()->Name(), "time");
        const auto range = sine_group.FindSampleRange(1.0, 2.0);
        EXPECT_EQ(range.first, 1000U);
        EXPECT_EQ(range.count, 1000U);

        mdf::SampleReader reader(sine_group, {*f.FindChannel("counter"), *f.FindChannel("sine")}, {2500, 100});
        ASSERT_TRUE(reader.Next());
        EXPECT_EQ(reader.Raw(0)[0], expected.counter[2500]);
        EXPECT_EQ(reader.Raw(1)[99], expected.sine[2599]);
        EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U) << version;
    }
}

/// Every channel's values as strings (numbers, texts or hex bytes).
std::vector<std::vector<std::string>> ReadAll(const mdf::ChannelGroup& group)
{
    std::vector<std::vector<std::string>> out;
    for (const auto& ch : group.Channels()) {
        std::vector<std::string> column;
        if (ch.IsNumeric()) {
            for (const double v : ch.ReadRaw()) {
                column.push_back(std::to_string(v));
            }
        } else if (ch.DataType() == mdf::DataType::ByteArray) {
            for (const auto& bytes : ch.ReadBytes()) {
                std::string s;
                for (const auto byte : bytes) {
                    s += std::to_string(static_cast<int>(byte)) + ",";
                }
                column.push_back(s);
            }
        } else {
            column = ch.ReadText();
        }
        for (const auto flag : ch.ReadInvalid()) {
            column.push_back(flag != 0 ? "invalid" : "valid");
        }
        out.push_back(std::move(column));
    }
    return out;
}

/// The first channel group named `name`.
std::optional<mdf::ChannelGroup> FindGroup(const mdf::File& f, std::string_view name)
{
    for (const auto& dg : f.DataGroups()) {
        for (const auto& cg : dg.ChannelGroups()) {
            if (cg.Name() == name) {
                return cg;
            }
        }
    }
    return std::nullopt;
}

/// Writes one group of every data type in `layout`, and a second group in row layout.
void WriteAllTypes(const std::filesystem::path& path, const mdf::WriterOptions& options, mdf::DataLayout layout)
{
    using mdf::DataType;
    auto writer = mdf::Writer::Create(path, options);
    auto group = writer.AddChannelGroup("all", {}, layout);
    std::vector<mdf::ChannelSpec> specs{mdf::ChannelSpec::Time()};
    for (const auto& [type, bits] : {std::pair{DataType::UnsignedLe, 8U}, std::pair{DataType::UnsignedBe, 13U},
                                     std::pair{DataType::SignedLe, 32U}, std::pair{DataType::SignedBe, 64U},
                                     std::pair{DataType::FloatLe, 16U}, std::pair{DataType::FloatBe, 32U},
                                     std::pair{DataType::FloatLe, 64U}}) {
        auto spec = mdf::ChannelSpec::Numeric("n" + std::to_string(specs.size()), type, bits);
        spec.hasInvalidationBit = specs.size() % 2 == 0;
        specs.push_back(spec);
    }
    specs.push_back(mdf::ChannelSpec::Text("fixed text", 6));
    specs.push_back(mdf::ChannelSpec::Text("vlsd text"));
    specs.push_back(mdf::ChannelSpec::Bytes("fixed bytes", 3));
    specs.push_back(mdf::ChannelSpec::Bytes("vlsd bytes"));
    std::vector<std::size_t> ids;
    for (const auto& spec : specs) {
        ids.push_back(group.AddChannel(spec));
    }
    auto rows = writer.AddChannelGroup("rows", {}, mdf::DataLayout::Row);
    const auto rows_t = rows.AddChannel(mdf::ChannelSpec::Time());
    const auto rows_v = rows.AddChannel(mdf::ChannelSpec::Numeric("rows value", DataType::UnsignedLe, 16));
    for (std::uint64_t i = 0; i < 700; ++i) {
        group.SetValue(ids[0], 0.01 * static_cast<double>(i));
        for (std::size_t k = 1; k <= 7; ++k) {
            group.SetValue(ids[k], static_cast<double>((i * k) % 100) - (k > 2 ? 50.0 : 0.0));
            if (specs[k].hasInvalidationBit) {
                group.SetInvalid(ids[k], (i + k) % 5 == 0);
            }
        }
        const std::string text = std::string(i % 9, static_cast<char>('a' + i % 26));
        group.SetText(ids[8], text);
        group.SetText(ids[9], text);
        const std::byte bytes[] = {static_cast<std::byte>(i), static_cast<std::byte>(i >> 8U), std::byte{7}};
        group.SetBytes(ids[10], bytes);
        group.SetBytes(ids[11], std::span(bytes).first(i % 4));
        group.AppendRecord();
        if (i % 2 == 0) {
            rows.SetValue(rows_t, 0.02 * static_cast<double>(i));
            rows.SetValue(rows_v, static_cast<double>(i));
            rows.AppendRecord();
        }
    }
    writer.Finalize();
}

TEST(ColumnWriter, EveryDataTypeAndCompression)
{
    using mdf::CompressionAlgorithm;
    const TempFile reference(".mf4");
    WriteAllTypes(reference.Path(), {.version = mdf::Version{430}}, mdf::DataLayout::Row);
    const auto ref = mdf::File::Open(reference.Path());
    const auto expected = ReadAll(*FindGroup(ref, "all"));
    const auto expected_rows = ReadAll(*FindGroup(ref, "rows"));

    for (const auto algorithm : {CompressionAlgorithm::None, CompressionAlgorithm::Deflate, CompressionAlgorithm::Zstd,
                                 CompressionAlgorithm::Lz4}) {
        for (const bool transpose : {false, true}) {
            const TempFile file(".mf4");
            WriteAllTypes(file.Path(),
                          {.version = mdf::Version{430},
                           .compression = {.algorithm = algorithm, .transpose = transpose},
                           .blockSize = 1000},
                          mdf::DataLayout::Column);
            RecordingLogger log;
            const auto f = mdf::File::Open(file.Path(), {.logger = &log});
            EXPECT_EQ(f.DataGroupCount(), 13U); // time + 11 column groups; rows
            // The column groups list the channels of "all" one by one.
            std::vector<std::vector<std::string>> actual;
            for (const auto& dg : f.DataGroups()) {
                const auto cg = dg.ChannelGroup(0);
                if (cg.Name() == "all") {
                    for (auto& column : ReadAll(cg)) {
                        actual.push_back(std::move(column));
                    }
                }
            }
            EXPECT_EQ(actual, expected) << static_cast<int>(algorithm) << transpose;
            EXPECT_EQ(ReadAll(*FindGroup(f, "rows")), expected_rows);
            EXPECT_FALSE(FindGroup(f, "rows")->MainGroup());
            EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
        }
    }
}

TEST(ColumnWriter, RequiresMdf420)
{
    const TempFile file(".mf4");
    ExpectError(mdf::errc::InvalidArgument, [&] {
        (void)mdf::Writer::Create(file.Path(), {.version = mdf::Version{410}, .layout = mdf::DataLayout::Column});
    });
    ExpectError(mdf::errc::InvalidArgument, [&] {
        (void)mdf::Writer::Create(file.Path(), {.version = mdf::Version{330}, .layout = mdf::DataLayout::Column});
    });
    {
        auto writer = mdf::Writer::Create(file.Path(), {.version = mdf::Version{410}});
        ExpectError(mdf::errc::InvalidArgument,
                    [&] { (void)writer.AddChannelGroup("g", {}, mdf::DataLayout::Column); });
    }
    auto writer = mdf::Writer::Create(file.Path(), {.layout = mdf::DataLayout::Column});
    EXPECT_EQ(writer.Version(), mdf::Version{420});
}

TEST(ColumnWriter, VirtualMasterAndEmptyGroup)
{
    const TempFile file(".mf4");
    {
        auto writer = mdf::Writer::Create(file.Path(), {.layout = mdf::DataLayout::Column});
        auto group = writer.AddChannelGroup("v");
        (void)group.AddChannel(mdf::ChannelSpec::VirtualTime(0.5));
        const auto x = group.AddChannel(mdf::ChannelSpec::Numeric("x", mdf::DataType::FloatLe, 32));
        for (int i = 0; i < 10; ++i) {
            group.SetValue(x, i * 2.0);
            group.AppendRecord();
        }
        auto empty = writer.AddChannelGroup("empty");
        (void)empty.AddChannel(mdf::ChannelSpec::Numeric("y", mdf::DataType::FloatLe, 64));
        writer.Finalize();
    }
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    const auto x = *f.FindChannel("x");
    EXPECT_EQ(x.ReadRaw().size(), 10U);
    EXPECT_EQ(x.Group().Master()->ReadPhysical()[4], 2.0);
    EXPECT_EQ(x.Group().FindSampleRange(1.0, 2.0).first, 2U);
    EXPECT_TRUE(f.FindChannel("y")->ReadRaw().empty());
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
}

} // namespace
