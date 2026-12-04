//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// MDF 3: reading hand-built files (Mdf3Builder) through the public API, and
// round trips through the MDF 3.30 writer.

#include <mdf/mdf.hpp>

#include "detail/data/bit_field.hpp"
#include "support/mdf3_builder.hpp"
#include "support/recording_logger.hpp"
#include "support/temp_file.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>

namespace {

using mdf::ChannelSpec;
using mdf::ConversionSpec;
using mdf::DataType;
using mdf::test::Mdf3Builder;
using mdf::test::RecordingLogger;
using mdf::test::TempFile;
namespace d = mdf::detail;

mdf::Error OpenError(const std::vector<std::byte>& bytes)
{
    const TempFile file(bytes);
    try {
        (void)mdf::File::Open(file.Path());
    } catch (const mdf::Error& e) {
        return e;
    }
    ADD_FAILURE() << "file opened";
    return mdf::Error(mdf::errc::IoError, "none");
}

/// Builds DG -> CG -> channels with `records` (raw record bytes) as data block.
struct GroupLayout
{
    std::vector<std::uint32_t> channels; ///< CN blocks, chained here
    std::uint16_t recordSize = 0;
    std::uint32_t records = 0;
    std::vector<std::byte> data;
    std::uint16_t recordIds = 0;
    std::uint32_t cgComment = 0;
};

std::uint32_t AddGroup(Mdf3Builder& b, const GroupLayout& g)
{
    for (std::size_t i = 0; i + 1 < g.channels.size(); ++i) {
        b.SetNext(g.channels[i], g.channels[i + 1]);
    }
    const auto data = b.Raw(g.data);
    const auto cg = b.Cg({.cnFirst = g.channels.empty() ? 0 : g.channels.front(),
                          .comment = g.cgComment,
                          .cnCount = static_cast<std::uint16_t>(g.channels.size()),
                          .recordSize = g.recordSize,
                          .records = g.records});
    return b.Dg({.cgFirst = cg, .data = data, .recordIds = g.recordIds});
}

void Put(std::vector<std::byte>& rec, std::uint32_t byte, std::uint8_t bit, std::uint8_t bits, std::uint64_t v,
         std::endian order = std::endian::little)
{
    d::WriteBits(rec.data(), d::BitLayout{byte, bit, bits, order}, v);
}

// --- reading -------------------------------------------------------------------

TEST(Mdf3Read, StructureMetadataAndBitFields)
{
    Mdf3Builder b(330, std::endian::little, 1252);
    const auto comment = b.Tx("Kommentar \xE9\x80"); // é€ in code page 1252
    const auto cc = b.Cc({.unit = "km/h", .type = 0, .count = 2, .params = b.Reals({-10.0, 0.5})});
    const auto long_name = b.Tx(std::string(40, 'L'));
    const auto ch_comment = b.Tx("channel comment");

    GroupLayout g;
    g.channels = {
        b.Cn({.channelType = 1, .shortName = "time", .bitCount = 64, .dataType = 3}),
        b.Cn({.conversion = cc,
              .comment = ch_comment,
              .shortName = "bits",
              .description = "ignored when a TX comment exists",
              .startOffset = 70,
              .bitCount = 14,
              .dataType = 0,
              .rangeValid = 1,
              .rangeMin = 0,
              .rangeMax = 16383}),
        b.Cn({.shortName = "short", .description = "be16 description", .startOffset = 88, .bitCount = 16,
              .dataType = 9, .longName = long_name}),
        // Old (3.00) CN without long name / display name / byte offset fields.
        b.Cn({.shortName = "old", .startOffset = 104, .bitCount = 8, .dataType = 1, .size = 218}),
    };
    g.recordSize = 14;
    g.records = 5;
    for (std::uint32_t i = 0; i < g.records; ++i) {
        std::vector<std::byte> rec(g.recordSize);
        Put(rec, 0, 0, 64, std::bit_cast<std::uint64_t>(0.1 * i));
        Put(rec, 8, 6, 14, 1000U + i);
        Put(rec, 11, 0, 16, 0x1234U + i, std::endian::big);
        Put(rec, 13, 0, 8, static_cast<std::uint8_t>(-3 - static_cast<int>(i)));
        g.data.insert(g.data.end(), rec.begin(), rec.end());
    }
    g.cgComment = b.Tx("10 ms");
    const auto dg = AddGroup(b, g);
    b.Header({.dgFirst = dg,
              .comment = comment,
              .dgCount = 1,
              .author = "me",
              .project = "proj",
              .timestampNs = 1'000'000'000'000'000'000,
              .utcOffsetH = 2,
              .timeQuality = 10});

    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
    EXPECT_EQ(f.Version().number, 330);
    EXPECT_EQ(f.Header().Comment(), "Kommentar \xC3\xA9\xE2\x82\xAC");
    EXPECT_EQ(f.Header().Author(), "me");
    EXPECT_EQ(f.Header().Project(), "proj");
    EXPECT_EQ(f.Header().Department(), "");
    EXPECT_EQ(f.Header().TimeQualityClass(), 10);
    EXPECT_FALSE(f.Header().IsLocalTime());
    EXPECT_EQ(f.Header().TimezoneOffset(), std::chrono::minutes(120));
    EXPECT_EQ(f.Header().StartTime().time_since_epoch().count(), 1'000'000'000'000'000'000 - 7'200'000'000'000);

    ASSERT_EQ(f.DataGroupCount(), 1U);
    EXPECT_TRUE(f.DataGroup(0).IsSorted());
    const auto group = f.DataGroup(0).ChannelGroup(0);
    EXPECT_EQ(group.Comment(), "10 ms");
    EXPECT_EQ(group.SampleCount(), 5U);
    ASSERT_TRUE(group.Master());
    EXPECT_EQ(group.Master()->Name(), "time");
    EXPECT_EQ(group.Master()->SyncType(), mdf::SyncType::Time);

    const auto bits = *group.FindChannel("bits");
    EXPECT_EQ(bits.ByteOffset(), 8U);
    EXPECT_EQ(bits.BitOffset(), 6U);
    EXPECT_EQ(bits.Unit(), "km/h");
    EXPECT_EQ(bits.Comment(), "channel comment");
    EXPECT_EQ(bits.ValueRange(), std::make_pair(0.0, 16383.0));
    EXPECT_EQ(bits.ReadRaw(), (std::vector<double>{1000, 1001, 1002, 1003, 1004}));
    EXPECT_EQ(bits.ReadPhysical()[4], -10.0 + 0.5 * 1004);

    const auto be = *f.FindChannel(std::string(40, 'L'));
    EXPECT_EQ(be.DataType(), DataType::UnsignedBe);
    EXPECT_EQ(be.Comment(), "be16 description");
    EXPECT_EQ(be.ReadRaw()[2], 0x1236);

    const auto old = *group.FindChannel("old");
    EXPECT_EQ(old.DataType(), DataType::SignedLe);
    EXPECT_EQ(old.ReadRaw()[1], -4.0);
    EXPECT_NEAR(group.Master()->ReadPhysical()[3], 0.3, 1e-12);
}

TEST(Mdf3Read, BigEndianDefaultByteOrder)
{
    Mdf3Builder b(330, std::endian::big);
    GroupLayout g;
    g.channels = {
        b.Cn({.channelType = 1, .shortName = "t", .bitCount = 64, .dataType = 3}), // default order: BE
        b.Cn({.shortName = "s16", .startOffset = 64, .bitCount = 16, .dataType = 1}),
        b.Cn({.shortName = "u16le", .startOffset = 80, .bitCount = 16, .dataType = 13}), // explicit LE
        b.Cn({.shortName = "f32", .startOffset = 96, .bitCount = 32, .dataType = 2}),
    };
    g.recordSize = 16;
    g.records = 3;
    for (std::uint32_t i = 0; i < g.records; ++i) {
        std::vector<std::byte> rec(g.recordSize);
        Put(rec, 0, 0, 64, std::bit_cast<std::uint64_t>(1.5 * i), std::endian::big);
        Put(rec, 8, 0, 16, static_cast<std::uint16_t>(-100 - static_cast<int>(i)), std::endian::big);
        Put(rec, 10, 0, 16, 500U + i);
        Put(rec, 12, 0, 32, std::bit_cast<std::uint32_t>(0.25F * static_cast<float>(i)), std::endian::big);
        g.data.insert(g.data.end(), rec.begin(), rec.end());
    }
    b.Header({.dgFirst = AddGroup(b, g), .dgCount = 1});

    const TempFile file(b.Bytes());
    const auto f = mdf::File::Open(file.Path());
    EXPECT_EQ(f.FindChannel("t")->DataType(), DataType::FloatBe);
    EXPECT_EQ(f.FindChannel("t")->ReadRaw(), (std::vector<double>{0.0, 1.5, 3.0}));
    EXPECT_EQ(f.FindChannel("s16")->ReadRaw(), (std::vector<double>{-100, -101, -102}));
    EXPECT_EQ(f.FindChannel("u16le")->ReadRaw(), (std::vector<double>{500, 501, 502}));
    EXPECT_EQ(f.FindChannel("f32")->ReadRaw(), (std::vector<double>{0.0, 0.25, 0.5}));
}

TEST(Mdf3Read, AllConversionTypes)
{
    Mdf3Builder b;
    const auto t_low = b.Tx("low");
    const auto t_high = b.Tx("high");
    const auto t_default = b.Tx("default");
    struct Case
    {
        std::string name;
        std::uint32_t cc;
    };
    const std::vector<Case> cases = {
        {"linear", b.Cc({.type = 0, .count = 2, .params = b.Reals({1.0, 2.0})})},
        {"table_interp", b.Cc({.type = 1, .count = 2, .params = b.Reals({0, 0, 10, 100})})},
        {"table_step", b.Cc({.type = 2, .count = 3, .params = b.Reals({0, 0, 10, 100, 20, 200})})},
        {"polynomial", b.Cc({.type = 6, .count = 6, .params = b.Reals({1, 2, 3, 4, 5, 0})})},
        {"poly_twos", b.Cc({.type = 6, .count = 6, .params = b.Reals({-1, 0, 0, -1, 0, 256})})},
        {"exponential", b.Cc({.type = 7, .count = 7, .params = b.Reals({1, 2, 3, 0, 5, 6, 7})})},
        {"exponential_p1", b.Cc({.type = 7, .count = 7, .params = b.Reals({0, 2, 3, 4, 5, 6, 7})})},
        {"logarithmic", b.Cc({.type = 8, .count = 7, .params = b.Reals({1, 2, 3, 0, 5, 6, 7})})},
        {"rational", b.Cc({.type = 9, .count = 6, .params = b.Reals({0, 2, 1, 0, 0, 1})})},
        {"formula", b.Cc({.type = 10, .count = 9, .params = [] {
                              std::vector<std::byte> p(256);
                              std::memcpy(p.data(), "X1 * 2 + 1", 10);
                              return p;
                          }()})},
        {"text_table", b.Cc({.type = 11, .count = 2, .params = b.TextTable({{0, "off"}, {1, "on"}})})},
        {"text_range",
         b.Cc({.type = 12,
               .count = 3,
               .params = b.TextRanges({{0, 0, t_default}, {0, 9, t_low}, {10, 19, t_high}})})},
        {"identity", b.Cc({.unit = "V", .type = 65535})},
    };

    GroupLayout g;
    for (std::size_t i = 0; i < cases.size(); ++i) {
        g.channels.push_back(b.Cn({.conversion = cases[i].cc,
                                   .shortName = cases[i].name,
                                   .startOffset = static_cast<std::uint16_t>(16 * i),
                                   .bitCount = 16,
                                   .dataType = 0}));
    }
    const std::vector<std::uint16_t> raw = {0, 5, 15, 25, 200};
    g.recordSize = static_cast<std::uint16_t>(2 * cases.size());
    g.records = static_cast<std::uint32_t>(raw.size());
    for (const auto r : raw) {
        std::vector<std::byte> rec(g.recordSize);
        for (std::size_t i = 0; i < cases.size(); ++i) {
            Put(rec, static_cast<std::uint32_t>(2 * i), 0, 16, r);
        }
        g.data.insert(g.data.end(), rec.begin(), rec.end());
    }
    b.Header({.dgFirst = AddGroup(b, g), .dgCount = 1});

    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
    const auto phys = [&](std::string_view name) { return f.FindChannel(name)->ReadPhysical(); };
    const auto text = [&](std::string_view name) { return f.FindChannel(name)->ReadText(); };

    EXPECT_EQ(phys("linear"), (std::vector<double>{1, 11, 31, 51, 401}));
    EXPECT_EQ(phys("table_interp"), (std::vector<double>{0, 50, 100, 100, 100}));
    // MDF 3 table without interpolation: next lower key (MDF 4 would pick the nearest).
    EXPECT_EQ(phys("table_step"), (std::vector<double>{0, 0, 100, 200, 200}));
    const auto expect = [](double actual, double expected, double x) {
        if (std::isnan(expected)) {
            EXPECT_TRUE(std::isnan(actual)) << x;
        } else {
            EXPECT_DOUBLE_EQ(actual, expected) << x;
        }
    };
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const double x = raw[i];
        expect(phys("polynomial")[i], (2 - 4 * (x - 5)) / (3 * (x - 5) - 1), x);
        expect(phys("exponential")[i], std::log(((x - 7) * 6 - 3) / 1) / 2, x);
        expect(phys("exponential_p1")[i], std::log((3 / (x - 7) - 6) / 4) / 5, x);
        expect(phys("logarithmic")[i], std::exp(((x - 7) * 6 - 3) / 1) / 2, x);
        expect(phys("rational")[i], 2 * x + 1, x);
        expect(phys("formula")[i], 2 * x + 1, x);
    }
    // Two's complement correction: values > 127 get 256 subtracted, then phys = x.
    EXPECT_EQ(phys("poly_twos"), (std::vector<double>{0, 5, 15, 25, -56}));

    EXPECT_EQ(text("text_table"), (std::vector<std::string>{"off", "", "", "", ""}));
    EXPECT_EQ(text("text_range"), (std::vector<std::string>{"low", "low", "high", "default", "default"}));
    EXPECT_EQ(f.FindChannel("text_range")->Conversion()->Type(), mdf::ConversionType::RangeToText);
    EXPECT_EQ(f.FindChannel("text_range")->Conversion()->ReferenceText(2), "default");
    EXPECT_EQ(f.FindChannel("formula")->Conversion()->Formula(), "X1 * 2 + 1");
    EXPECT_EQ(f.FindChannel("polynomial")->Conversion()->Type(), mdf::ConversionType::Polynomial);
    EXPECT_EQ(f.FindChannel("identity")->Unit(), "V");
    EXPECT_EQ(phys("identity"), (std::vector<double>{0, 5, 15, 25, 200}));
}

TEST(Mdf3Read, LargeConversionTableBeyondBlockSizeField)
{
    // The UINT16 block size overflows for large tables; the count is authoritative.
    Mdf3Builder b;
    std::vector<std::byte> params;
    constexpr std::uint16_t pairs = 5000;
    for (std::uint16_t i = 0; i < pairs; ++i) {
        const auto p = b.Reals({static_cast<double>(i), static_cast<double>(i) * 3.0});
        params.insert(params.end(), p.begin(), p.end());
    }
    const auto cc = b.Cc({.type = 1, .count = pairs, .params = params, .declaredSize = 65535});
    GroupLayout g;
    g.channels = {b.Cn({.conversion = cc, .shortName = "x", .bitCount = 16, .dataType = 0})};
    g.recordSize = 2;
    g.records = 1;
    g.data = {std::byte{0x10}, std::byte{0x27}}; // 10000 -> beyond the table
    b.Header({.dgFirst = AddGroup(b, g), .dgCount = 1});
    const TempFile file(b.Bytes());
    const auto f = mdf::File::Open(file.Path());
    EXPECT_EQ(f.FindChannel("x")->Conversion()->Values().size(), 2U * pairs);
    EXPECT_EQ(f.FindChannel("x")->ReadPhysical()[0], 3.0 * (pairs - 1));
}

TEST(Mdf3Read, VirtualTimeChannelRecordIdsAndDateTime)
{
    Mdf3Builder b(320);
    const auto date_cc = b.Cc({.type = 132});
    GroupLayout g;
    g.channels = {
        b.Cn({.channelType = 1, .shortName = "t", .bitCount = 0, .dataType = 3, .samplingRate = 0.01}),
        b.Cn({.shortName = "v", .startOffset = 0, .bitCount = 8, .dataType = 0}),
        b.Cn({.conversion = date_cc, .shortName = "date", .startOffset = 8, .bitCount = 56, .dataType = 8}),
    };
    g.recordSize = 8;
    g.records = 4;
    g.recordIds = 2; // record ID before and after each record
    for (std::uint8_t i = 0; i < g.records; ++i) {
        g.data.push_back(std::byte{7});
        g.data.push_back(static_cast<std::byte>(10 + i));
        for (int k = 0; k < 7; ++k) {
            g.data.push_back(static_cast<std::byte>(i + k));
        }
        g.data.push_back(std::byte{7});
    }
    b.Header({.dgFirst = AddGroup(b, g), .dgCount = 1, .date = "24:12:2019", .time = "18:30:05"});

    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
    // No time stamp: the date/time strings give the start (local time).
    EXPECT_TRUE(f.Header().IsLocalTime());
    EXPECT_EQ(f.Header().StartTime().time_since_epoch().count(), 1'577'212'205'000'000'000);

    const auto t = *f.FindChannel("t");
    EXPECT_EQ(t.Type(), mdf::ChannelType::VirtualMaster);
    EXPECT_TRUE(t.IsMaster());
    const auto times = t.ReadPhysical();
    ASSERT_EQ(times.size(), 4U);
    EXPECT_DOUBLE_EQ(times[3], 0.03);
    std::vector<std::int64_t> exact(4);
    EXPECT_THROW((void)t.ReadRawInto({}, std::span(exact)), mdf::Error); // index * rate is not an integer

    EXPECT_EQ(f.DataGroup(0).RecordIdSize(), 1U);
    EXPECT_EQ(f.FindChannel("v")->ReadRaw(), (std::vector<double>{10, 11, 12, 13}));
    const auto date = *f.FindChannel("date");
    EXPECT_EQ(date.DataType(), DataType::CanOpenDate);
    EXPECT_EQ(date.ReadBytes()[2][0], std::byte{2});
}

TEST(Mdf3Read, ChannelExtensionsBecomeSources)
{
    Mdf3Builder b;
    std::vector<std::byte> dim;
    {
        Mdf3Builder tmp;
        tmp.Bytes().clear();
        tmp.Put<std::uint16_t>(2);
        tmp.Put<std::uint16_t>(3);
        tmp.Put<std::uint32_t>(0xABCD);
        tmp.Chars("description", 80);
        tmp.Chars("ECU1", 32);
        dim = tmp.Bytes();
    }
    std::vector<std::byte> can;
    {
        Mdf3Builder tmp;
        tmp.Bytes().clear();
        tmp.Put<std::uint16_t>(19);
        tmp.Put<std::uint32_t>(0x123);
        tmp.Put<std::uint32_t>(2);
        tmp.Chars("EngineData", 36);
        tmp.Chars("Gateway", 36);
        can = tmp.Bytes();
    }
    const auto ce_dim = b.Ce(dim);
    const auto ce_can = b.Ce(can);
    GroupLayout g;
    g.channels = {b.Cn({.extension = ce_dim, .shortName = "a", .bitCount = 8}),
                  b.Cn({.extension = ce_can, .shortName = "b", .startOffset = 8, .bitCount = 8}),
                  b.Cn({.extension = ce_can, .shortName = "c", .startOffset = 16, .bitCount = 8})};
    g.recordSize = 3;
    b.Header({.dgFirst = AddGroup(b, g), .dgCount = 1});

    const TempFile file(b.Bytes());
    const auto f = mdf::File::Open(file.Path());
    const auto a = *f.FindChannel("a")->Source();
    EXPECT_EQ(a.Type(), mdf::SourceType::Ecu);
    EXPECT_EQ(a.Name(), "ECU1");
    EXPECT_EQ(a.Path(), "description");
    EXPECT_EQ(a.Comment(), "module 3, address 0xABCD");
    const auto c = *f.FindChannel("c")->Source();
    EXPECT_EQ(c.Type(), mdf::SourceType::Bus);
    EXPECT_EQ(c.BusType(), mdf::BusType::Can);
    EXPECT_EQ(c.Name(), "EngineData");
    EXPECT_EQ(c.Path(), "Gateway");
    EXPECT_EQ(c.Comment(), "CAN message 0x123, channel 2");
}

TEST(Mdf3Read, BrokenStructureIsReported)
{
    const auto base = [](auto&& modify) {
        Mdf3Builder b;
        GroupLayout g;
        g.channels = {b.Cn({.shortName = "a", .bitCount = 8})};
        g.recordSize = 1;
        g.records = 1;
        g.data = {std::byte{1}};
        const auto dg = AddGroup(b, g);
        b.Header({.dgFirst = dg, .dgCount = 1});
        modify(b, dg, g.channels[0]);
        return b.Bytes();
    };

    // DG list cycle
    EXPECT_EQ(OpenError(base([](Mdf3Builder& b, std::uint32_t dg, std::uint32_t) { b.SetNext(dg, dg); })).code(),
              mdf::errc::FormatError);
    // CN next link beyond the end of the file
    EXPECT_EQ(
        OpenError(base([](Mdf3Builder& b, std::uint32_t, std::uint32_t cn) { b.SetNext(cn, 0x7FFFFFFF); })).code(),
        mdf::errc::InvalidLink);
    // CN next link to a TX block
    EXPECT_EQ(OpenError(base([](Mdf3Builder& b, std::uint32_t, std::uint32_t cn) { b.SetNext(cn, b.Tx("x")); }))
                  .code(),
              mdf::errc::InvalidLink);
    // three record IDs
    EXPECT_EQ(OpenError(base([](Mdf3Builder& b, std::uint32_t dg, std::uint32_t) {
                  b.Bytes()[dg + 22] = std::byte{3};
              })).code(),
              mdf::errc::FormatError);
    // HD block too small
    auto small_hd = base([](Mdf3Builder&, std::uint32_t, std::uint32_t) {});
    small_hd[66] = std::byte{100};
    EXPECT_EQ(OpenError(small_hd).code(), mdf::errc::FormatError);

    // Broken optional blocks: logged, treated as NIL.
    RecordingLogger log;
    const TempFile file(base([](Mdf3Builder& b, std::uint32_t, std::uint32_t cn) {
        b.SetU32(cn + 8, 0x7FFFFFF0);  // CC link outside the file
        b.SetU32(cn + 20, b.Cc({}) );  // comment link to a CC block
    }));
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 2U);
    EXPECT_FALSE(f.FindChannel("a")->Conversion());
}

TEST(Mdf3Read, DataBeyondEndOfFileIsClipped)
{
    Mdf3Builder b;
    GroupLayout g;
    g.channels = {b.Cn({.shortName = "a", .bitCount = 16})};
    g.recordSize = 2;
    g.records = 100; // only 3 present at the end of the file
    const auto dg = AddGroup(b, g);
    b.Header({.dgFirst = dg, .dgCount = 1});
    b.SetU32(dg + 16, static_cast<std::uint32_t>(b.Bytes().size())); // data link
    b.Bytes().insert(b.Bytes().end(), 6, std::byte{0x11});

    const TempFile file(b.Bytes());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_EQ(f.FindChannel("a")->ReadRaw(), (std::vector<double>{0x1111, 0x1111, 0x1111}));
    EXPECT_GE(log.Count("exceeds the end of the file", mdf::Severity::Warning), 1U);
}

// --- writing -------------------------------------------------------------------

std::size_t CountSpoolFiles(const std::filesystem::path& path)
{
    std::size_t n = 0;
    const auto prefix = path.filename().string() + ".~mdflib";
    for (const auto& e : std::filesystem::directory_iterator(path.parent_path())) {
        if (e.path().filename().string().starts_with(prefix)) {
            ++n;
        }
    }
    return n;
}

TEST(Mdf3Write, RoundTripAllTypesAndMetadata)
{
    const std::string comment = "Pr\xC3\xBC" "fung \xE2\x82\xAC"; // Prüfung € (code page 1252 in the file)
    const std::string e_acute = "\xC3\xA9";
    const TempFile file(".mdf");
    constexpr std::size_t n = 300;
    {
        auto writer = mdf::Writer::Create(file.Path(), {.version = mdf::Version{330}, .blockSize = 1000});
        EXPECT_EQ(writer.Version().number, 330);
        writer.SetStartTime(mdf::TimePoint(std::chrono::seconds(1'600'000'000)));
        writer.SetTimezone(std::chrono::minutes(60), std::chrono::minutes(60));
        writer.SetComment(comment);
        writer.SetAuthor("author");
        writer.SetSubject("subject");
        writer.SetProperty("custom", "dropped in MDF 3");

        auto g = writer.AddChannelGroup("group", "group comment");
        const auto t = g.AddChannel(ChannelSpec::VirtualTime(0.01, 2.0));
        const auto u8 = g.AddChannel(ChannelSpec::Numeric("u8", DataType::UnsignedLe, 8));
        const auto u12 = g.AddChannel(ChannelSpec::Numeric("u12", DataType::UnsignedBe, 12));
        const auto i64 = g.AddChannel(ChannelSpec::Numeric("i64", DataType::SignedLe, 64));
        const auto f32be = g.AddChannel(ChannelSpec::Numeric("f32be", DataType::FloatBe, 32));
        auto lin = ChannelSpec::Numeric("lin", DataType::SignedLe, 16, "km/h");
        lin.conversion = ConversionSpec::Linear(-1.0, 0.5);
        lin.comment = "a comment";
        const auto lin_ix = g.AddChannel(lin);
        const auto unit_only = g.AddChannel(ChannelSpec::Numeric("unit_only", DataType::FloatLe, 64, "V"));
        const auto text = g.AddChannel(ChannelSpec::Text("text", 12));
        const auto bytes = g.AddChannel(ChannelSpec::Bytes("bytes", 3));
        auto date_spec = ChannelSpec::Bytes("date", 7);
        date_spec.dataType = DataType::CanOpenDate;
        const auto date = g.AddChannel(date_spec);
        const auto long_name = g.AddChannel(ChannelSpec::Numeric(std::string(50, 'n'), DataType::UnsignedLe, 8));
        const auto padding = g.AddChannel(ChannelSpec::Bytes("padding", 9000));
        const auto far = g.AddChannel(ChannelSpec::Numeric("far", DataType::UnsignedLe, 32));

        for (std::size_t i = 0; i < n; ++i) {
            const auto x = static_cast<double>(i);
            g.SetValue(u8, x);
            g.SetValue(u12, x * 10);
            g.SetInteger(i64, -static_cast<std::int64_t>(i) * 1'000'000'000'000);
            g.SetValue(f32be, x / 4);
            g.SetValue(lin_ix, x);
            g.SetValue(unit_only, -x);
            g.SetText(text, e_acute + std::to_string(i));
            const std::byte b3[] = {std::byte{1}, static_cast<std::byte>(i), std::byte{3}};
            g.SetBytes(bytes, b3);
            g.SetBytes(date, b3);
            g.SetValue(long_name, 7);
            g.SetBytes(padding, b3);
            g.SetValue(far, x * 3);
            g.AppendRecord();
        }
        (void)t;
        writer.Finalize();
    }
    EXPECT_EQ(CountSpoolFiles(file.Path()), 0U);

    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
    EXPECT_TRUE(f.IsFinalized());
    EXPECT_EQ(f.Version().number, 330);
    EXPECT_EQ(f.ProgramId(), "mdflib");
    EXPECT_EQ(f.Header().Comment(), comment);
    EXPECT_EQ(f.Header().Author(), "author");
    EXPECT_EQ(f.Header().Subject(), "subject");
    EXPECT_FALSE(f.Header().Property("custom"));
    EXPECT_EQ(f.Header().StartTime().time_since_epoch(), std::chrono::seconds(1'600'000'000));
    EXPECT_EQ(f.Header().TimezoneOffset(), std::chrono::minutes(60));

    const auto g = f.DataGroup(0).ChannelGroup(0);
    EXPECT_EQ(g.Comment(), "group comment");
    EXPECT_EQ(g.SampleCount(), n);
    const auto time = g.Master()->ReadPhysical();
    EXPECT_DOUBLE_EQ(time[0], 2.0);
    EXPECT_DOUBLE_EQ(time[100], 3.0);
    EXPECT_EQ(g.Master()->Unit(), "s");
    for (const std::size_t i : {std::size_t{0}, std::size_t{1}, std::size_t{255}, n - 1}) {
        const auto x = static_cast<double>(i);
        const mdf::SampleRange one{i, 1};
        EXPECT_EQ(g.FindChannel("u8")->ReadRaw(one)[0], std::min(x, 255.0));
        EXPECT_EQ(g.FindChannel("u12")->ReadRaw(one)[0], std::min(x * 10, 4095.0));
        std::int64_t v = 0;
        (void)g.FindChannel("i64")->ReadRawInto(one, std::span(&v, 1));
        EXPECT_EQ(v, -static_cast<std::int64_t>(i) * 1'000'000'000'000);
        EXPECT_EQ(g.FindChannel("f32be")->ReadRaw(one)[0], x / 4);
        EXPECT_EQ(g.FindChannel("lin")->ReadPhysical(one)[0], -1.0 + 0.5 * x);
        EXPECT_EQ(g.FindChannel("unit_only")->ReadPhysical(one)[0], -x);
        EXPECT_EQ(g.FindChannel("text")->ReadText(one)[0], e_acute + std::to_string(i));
        EXPECT_EQ(g.FindChannel("bytes")->ReadBytes(one)[0][1], static_cast<std::byte>(i));
        EXPECT_EQ(g.FindChannel("far")->ReadRaw(one)[0], 3 * x);
    }
    EXPECT_EQ(g.FindChannel("lin")->Unit(), "km/h");
    EXPECT_EQ(g.FindChannel("lin")->Comment(), "a comment");
    EXPECT_EQ(g.FindChannel("unit_only")->Unit(), "V");
    EXPECT_EQ(g.FindChannel("text")->DataType(), DataType::StringLatin1);
    EXPECT_EQ(g.FindChannel("date")->DataType(), DataType::CanOpenDate);
    EXPECT_EQ(g.FindChannel(std::string(50, 'n'))->ReadRaw({0, 1})[0], 7.0);
    EXPECT_EQ(g.FindChannel("far")->ByteOffset(), g.FindChannel("padding")->ByteOffset() + 9000);
    EXPECT_GT(g.FindChannel("far")->ByteOffset(), 8191U);
}

TEST(Mdf3Write, ConversionsRoundTrip)
{
    const TempFile file(".mdf");
    {
        auto writer = mdf::Writer::Create(file.Path(), {.version = mdf::Version{330}});
        auto g = writer.AddChannelGroup();
        const auto add = [&](std::string name, ConversionSpec cc) {
            auto spec = ChannelSpec::Numeric(std::move(name), DataType::UnsignedLe, 16);
            spec.conversion = std::move(cc);
            return g.AddChannel(spec);
        };
        const double rat[] = {0, 2, 1, 0, 0, 1};
        add("rational", ConversionSpec::Rational(rat));
        add("formula", ConversionSpec::Algebraic("X * 3"));
        const std::pair<double, double> table[] = {{0, 0}, {10, 100}};
        add("interp", ConversionSpec::Table(table, true));
        add("step", ConversionSpec::Table(table, false));
        const std::pair<double, std::string> states[] = {{0, "off"}, {1, "on"}};
        add("v2t", ConversionSpec::ValueToText(states));
        const ConversionSpec::TextRange ranges[] = {{0, 4, "low"}, {5, 9, "mid"}};
        add("r2t", ConversionSpec::RangeToText(ranges, "other"));
        ConversionSpec poly;
        poly.type = mdf::ConversionType::Polynomial;
        poly.values = {-1, 0, 0, -1, 0, 0};
        add("poly", poly);
        for (const double x : {0.0, 1.0, 5.0, 12.0}) {
            g.AppendRecord(std::vector<double>(7, x));
        }
        writer.Finalize();
    }
    const auto f = mdf::File::Open(file.Path());
    const auto phys = [&](std::string_view name) { return f.FindChannel(name)->ReadPhysical(); };
    EXPECT_EQ(phys("rational"), (std::vector<double>{1, 3, 11, 25}));
    EXPECT_EQ(phys("formula"), (std::vector<double>{0, 3, 15, 36}));
    EXPECT_EQ(phys("interp"), (std::vector<double>{0, 10, 50, 100}));
    EXPECT_EQ(phys("step"), (std::vector<double>{0, 0, 0, 100}));
    EXPECT_EQ(phys("poly"), (std::vector<double>{0, 1, 5, 12}));
    EXPECT_EQ(f.FindChannel("v2t")->ReadText(), (std::vector<std::string>{"off", "on", "", ""}));
    EXPECT_EQ(f.FindChannel("r2t")->ReadText(), (std::vector<std::string>{"low", "low", "mid", "other"}));
}

TEST(Mdf3Write, InterleavedGroupsUseSpoolFiles)
{
    const TempFile file(".mdf");
    {
        auto writer = mdf::Writer::Create(file.Path(), {.version = mdf::Version{330}, .blockSize = 64});
        std::vector<mdf::ChannelGroupWriter> groups;
        for (int k = 0; k < 3; ++k) {
            auto g = writer.AddChannelGroup("g" + std::to_string(k));
            (void)g.AddChannel(ChannelSpec::Time());
            (void)g.AddChannel(ChannelSpec::Numeric("v" + std::to_string(k), DataType::SignedLe, 32));
            groups.push_back(g);
        }
        for (int i = 0; i < 500; ++i) {
            for (int k = 0; k < 3; ++k) {
                if (k == 2 && i % 2 != 0) {
                    continue;
                }
                groups[static_cast<std::size_t>(k)].AppendRecord(
                    std::vector<double>{i * 0.001, static_cast<double>(i * (k + 1))});
            }
        }
        EXPECT_EQ(CountSpoolFiles(file.Path()), 2U);
        writer.Finalize();
    }
    EXPECT_EQ(CountSpoolFiles(file.Path()), 0U);
    const auto f = mdf::File::Open(file.Path());
    ASSERT_EQ(f.DataGroupCount(), 3U);
    for (int k = 0; k < 3; ++k) {
        const auto values = f.FindChannel("v" + std::to_string(k))->ReadRaw();
        ASSERT_EQ(values.size(), k == 2 ? 250U : 500U);
        for (std::size_t i = 0; i < values.size(); ++i) {
            const auto rec = static_cast<double>(k == 2 ? 2 * i : i);
            ASSERT_EQ(values[i], rec * (k + 1)) << k << " " << i;
        }
    }
}

TEST(Mdf3Write, UnsupportedSpecsAreRejected)
{
    const TempFile file(".mdf");
    auto writer = mdf::Writer::Create(file.Path(), {.version = mdf::Version{330}});
    auto g = writer.AddChannelGroup();
    const auto rejects = [&](ChannelSpec spec) {
        try {
            (void)g.AddChannel(spec);
            ADD_FAILURE() << spec.name << " accepted";
        } catch (const mdf::Error& e) {
            EXPECT_EQ(e.code(), mdf::errc::InvalidArgument) << e.what();
        }
    };
    rejects(ChannelSpec::Text("vlsd"));
    rejects(ChannelSpec::Bytes("vlsd bytes"));
    rejects(ChannelSpec::Numeric("f16", DataType::FloatLe, 16));
    auto inval = ChannelSpec::Numeric("inval", DataType::UnsignedLe, 8);
    inval.hasInvalidationBit = true;
    rejects(inval);
    auto mime = ChannelSpec::Bytes("mime", 4);
    mime.dataType = DataType::MimeSample;
    rejects(mime);
    auto angle = ChannelSpec::Time("angle");
    angle.syncType = mdf::SyncType::Angle;
    rejects(angle);
    auto v2v = ChannelSpec::Numeric("v2v", DataType::UnsignedLe, 8);
    const ConversionSpec::Range ranges[] = {{0, 1, 5}};
    v2v.conversion = ConversionSpec::RangeToValue(ranges, 0);
    rejects(v2v);
    auto v2t = ChannelSpec::Numeric("v2t default", DataType::UnsignedLe, 8);
    const std::pair<double, std::string> states[] = {{0, "off"}};
    v2t.conversion = ConversionSpec::ValueToText(states, "default");
    rejects(v2t);
    auto formula = ChannelSpec::Numeric("long formula", DataType::UnsignedLe, 8);
    formula.conversion = ConversionSpec::Algebraic("X" + std::string(300, '+') + "1");
    rejects(formula);
    (void)g.AddChannel(ChannelSpec::Bytes("big", 65000));
    rejects(ChannelSpec::Bytes("too big", 1000)); // record > 65535 bytes
    EXPECT_EQ(g.ChannelCount(), 1U);
}

} // namespace
