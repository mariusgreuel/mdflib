//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// MDF 4 writer: round trips through the reader for every data type and
// compression setting, metadata, validation and error handling.

#include <mdf/mdf.hpp>

#include "support/recording_logger.hpp"
#include "support/temp_file.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <fstream>
#include <limits>
#include <numbers>

namespace {

using mdf::ChannelSpec;
using mdf::CompressionAlgorithm;
using mdf::ConversionSpec;
using mdf::DataType;
using mdf::test::RecordingLogger;
using mdf::test::TempFile;

constexpr std::size_t n_records = 1500;

std::string FileId(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::string id(8, '\0');
    in.read(id.data(), 8);
    return id;
}

std::string Label(std::size_t i)
{
    return "rec " + std::to_string(i) + std::string(i % 7, '*') + (i % 3 == 0 ? "\xC3\xA4\xE2\x82\xAC" : "");
}

std::vector<std::byte> Blob(std::size_t i)
{
    std::vector<std::byte> b(i % 5);
    for (std::size_t k = 0; k < b.size(); ++k) {
        b[k] = static_cast<std::byte>(i + k);
    }
    return b;
}

struct Settings
{
    const char* name = "";
    mdf::Compression compression{};
};

class WriterRoundTrip : public testing::TestWithParam<Settings>
{
protected:
    void Write(std::size_t block_size = 997)
    {
        auto writer =
            mdf::Writer::Create(m_file.Path(), {.compression = GetParam().compression, .blockSize = block_size});
        auto g = writer.AddChannelGroup("all types", "group comment");

        const auto t = g.AddChannel(ChannelSpec::Time());
        const auto u8 = g.AddChannel(ChannelSpec::Numeric("u8", DataType::UnsignedLe, 8));
        const auto u12 = g.AddChannel(ChannelSpec::Numeric("u12", DataType::UnsignedLe, 12));
        const auto i16be = g.AddChannel(ChannelSpec::Numeric("i16be", DataType::SignedBe, 16));
        const auto i64 = g.AddChannel(ChannelSpec::Numeric("i64", DataType::SignedLe, 64));
        const auto u64be = g.AddChannel(ChannelSpec::Numeric("u64be", DataType::UnsignedBe, 64));
        const auto f16 = g.AddChannel(ChannelSpec::Numeric("f16", DataType::FloatLe, 16));
        const auto f32be = g.AddChannel(ChannelSpec::Numeric("f32be", DataType::FloatBe, 32));
        auto lin = ChannelSpec::Numeric("lin", DataType::SignedLe, 32, "km/h");
        lin.conversion = ConversionSpec::Linear(-10.0, 0.5, "ignored: channel unit wins");
        lin.hasInvalidationBit = true;
        lin.comment = "linear";
        lin.precision = std::uint8_t{2};
        const auto lin_ix = g.AddChannel(lin);
        auto state = ChannelSpec::Numeric("state", DataType::UnsignedLe, 8);
        const std::pair<double, std::string> states[] = {{0, "off"}, {1, "on"}};
        state.conversion = ConversionSpec::ValueToText(states, "error");
        state.hasInvalidationBit = true;
        const auto state_ix = g.AddChannel(state);
        auto latin = ChannelSpec::Text("latin1", 6);
        latin.dataType = DataType::StringLatin1;
        const auto latin_ix = g.AddChannel(latin);
        const auto fixed_utf8 = g.AddChannel(ChannelSpec::Text("utf8", 12));
        auto u16 = ChannelSpec::Text("utf16be", 10);
        u16.dataType = DataType::StringUtf16Be;
        const auto utf16be = g.AddChannel(u16);
        const auto vlsd = g.AddChannel(ChannelSpec::Text("vlsd"));
        auto vlsd16 = ChannelSpec::Text("vlsd16");
        vlsd16.dataType = DataType::StringUtf16Le;
        const auto vlsd16_ix = g.AddChannel(vlsd16);
        const auto blob = g.AddChannel(ChannelSpec::Bytes("blob", 3));
        const auto vblob = g.AddChannel(ChannelSpec::Bytes("vblob"));
        auto idx = ChannelSpec::VirtualTime(0.5, 100.0, "vtime");
        idx.type = mdf::ChannelType::VirtualData;
        idx.syncType = mdf::SyncType::None;
        (void)g.AddChannel(idx);

        for (std::size_t i = 0; i < n_records; ++i) {
            const auto x = static_cast<double>(i);
            g.SetValue(t, x * 0.01);
            g.SetValue(u8, x); // saturates at 255
            g.SetUnsigned(u12, i % 4096);
            g.SetInteger(i16be, static_cast<std::int64_t>(i) - 700);
            g.SetInteger(i64, std::numeric_limits<std::int64_t>::min() + static_cast<std::int64_t>(i));
            g.SetUnsigned(u64be, (std::uint64_t{1} << 63U) + i);
            g.SetValue(f16, x * 0.25);
            g.SetValue(f32be, -x / 8.0);
            g.SetInteger(lin_ix, static_cast<std::int64_t>(i));
            g.SetInvalid(lin_ix, i % 4 == 0);
            g.SetUnsigned(state_ix, i % 3);
            g.SetInvalid(state_ix, i % 5 == 0);
            g.SetText(latin_ix, "\xC3\xA4" + std::to_string(i % 100)); // "ä" + number
            g.SetText(fixed_utf8, Label(i));
            g.SetText(utf16be, Label(i));
            if (i % 10 != 9) { // sample and hold every 10th record
                g.SetText(vlsd, Label(i));
            }
            g.SetText(vlsd16_ix, Label(i));
            g.SetBytes(blob, Blob(i));
            g.SetBytes(vblob, Blob(i));
            g.AppendRecord();
        }
        EXPECT_EQ(g.RecordCount(), n_records);
        writer.Finalize();
        EXPECT_TRUE(writer.IsFinalized());
    }

    TempFile m_file{".mf4"};
};

TEST_P(WriterRoundTrip, AllDataTypes)
{
    Write();
    EXPECT_EQ(FileId(m_file.Path()), "MDF     ");

    RecordingLogger log;
    const auto f = mdf::File::Open(m_file.Path(), {.logger = &log});
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
    const auto ch = [&](std::string_view name) { return *f.FindChannel(name); };

    const auto group = f.DataGroup(0).ChannelGroup(0);
    EXPECT_EQ(group.Name(), "all types");
    EXPECT_EQ(group.Comment(), "group comment");
    EXPECT_EQ(group.SampleCount(), n_records);
    EXPECT_EQ(group.Master()->Name(), "time");

    std::vector<std::int64_t> i64_values(n_records);
    ASSERT_EQ(ch("i64").ReadRawInto({}, i64_values), n_records);
    std::vector<std::uint64_t> u64_values(n_records);
    ASSERT_EQ(ch("u64be").ReadRawInto({}, u64_values), n_records);

    const auto time = ch("time").ReadPhysical();
    const auto u8 = ch("u8").ReadRaw();
    const auto u12 = ch("u12").ReadRaw();
    const auto i16 = ch("i16be").ReadRaw();
    const auto f16 = ch("f16").ReadPhysical();
    const auto f32 = ch("f32be").ReadPhysical();
    const auto lin = ch("lin").ReadPhysical();
    const auto lin_invalid = ch("lin").ReadInvalid();
    const auto state = ch("state").ReadText();
    const auto state_invalid = ch("state").ReadInvalid();
    const auto latin = ch("latin1").ReadText();
    const auto utf8 = ch("utf8").ReadText();
    const auto utf16 = ch("utf16be").ReadText();
    const auto vlsd = ch("vlsd").ReadText();
    const auto vlsd16 = ch("vlsd16").ReadText();
    const auto blob = ch("blob").ReadBytes();
    const auto vblob = ch("vblob").ReadBytes();
    const auto vtime = ch("vtime").ReadPhysical();

    for (std::size_t i = 0; i < n_records; ++i) {
        const auto x = static_cast<double>(i);
        ASSERT_EQ(time[i], x * 0.01) << i;
        ASSERT_EQ(u8[i], std::min(x, 255.0)) << i;
        ASSERT_EQ(u12[i], static_cast<double>(i % 4096)) << i;
        ASSERT_EQ(i16[i], x - 700.0) << i;
        ASSERT_EQ(i64_values[i], std::numeric_limits<std::int64_t>::min() + static_cast<std::int64_t>(i)) << i;
        ASSERT_EQ(u64_values[i], (std::uint64_t{1} << 63U) + i) << i;
        ASSERT_NEAR(f16[i], x * 0.25, x * 0.25 / 1024.0) << i; // half precision
        ASSERT_EQ(f32[i], -x / 8.0) << i;
        ASSERT_EQ(lin[i], -10.0 + 0.5 * x) << i;
        ASSERT_EQ(lin_invalid[i], i % 4 == 0 ? 1 : 0) << i;
        ASSERT_EQ(state[i], i % 3 == 0 ? "off" : i % 3 == 1 ? "on" : "error") << i;
        ASSERT_EQ(state_invalid[i], i % 5 == 0 ? 1 : 0) << i;
        ASSERT_EQ(latin[i], "\xC3\xA4" + std::to_string(i % 100)) << i;
        const auto label = Label(i);
        ASSERT_TRUE(label.starts_with(utf8[i]) && utf8[i].size() + 4 > std::min<std::size_t>(label.size(), 12))
            << "fixed UTF-8 field truncated at a character boundary: " << utf8[i];
        ASSERT_TRUE(label.starts_with(utf16[i])) << utf16[i];
        ASSERT_EQ(vlsd[i], i % 10 == 9 ? Label(i - 1) : label) << "sample and hold, " << i;
        ASSERT_EQ(vlsd16[i], label) << i;
        auto expected_blob = Blob(i);
        ASSERT_EQ(vblob[i], expected_blob) << i;
        expected_blob.resize(3);
        ASSERT_EQ(blob[i], expected_blob) << "zero-padded, " << i;
        ASSERT_EQ(vtime[i], 100.0 + 0.5 * x) << i;
    }

    const auto lin_ch = ch("lin");
    EXPECT_EQ(lin_ch.Unit(), "km/h");
    EXPECT_EQ(lin_ch.Comment(), "linear");
    EXPECT_EQ(lin_ch.Precision(), 2);
    EXPECT_TRUE(lin_ch.HasInvalidationBit());
    EXPECT_EQ(ch("time").Unit(), "s");
    EXPECT_EQ(ch("vlsd").Type(), mdf::ChannelType::VariableLength);
    EXPECT_EQ(ch("vtime").Type(), mdf::ChannelType::VirtualData);
}

TEST_P(WriterRoundTrip, CompressionShrinksRecordData)
{
    Write(std::size_t{64} << 10U);
    const auto size = std::filesystem::file_size(m_file.Path());
    if (GetParam().compression.algorithm == CompressionAlgorithm::None) {
        EXPECT_GT(size, n_records * 60);
    } else {
        EXPECT_LT(size, n_records * 60) << "compressed file should be smaller than the records";
    }
}

INSTANTIATE_TEST_SUITE_P(
    Compression, WriterRoundTrip,
    testing::Values(Settings{"None", {}}, Settings{"Deflate", {.algorithm = CompressionAlgorithm::Deflate}},
                    Settings{"DeflatePlain", {.algorithm = CompressionAlgorithm::Deflate, .transpose = false}},
                    Settings{"Zstd", {.algorithm = CompressionAlgorithm::Zstd}},
                    Settings{"Lz4", {.algorithm = CompressionAlgorithm::Lz4, .transpose = true, .level = 1}}),
    [](const testing::TestParamInfo<Settings>& param_info) { return std::string(param_info.param.name); });

// --- versions and options ---------------------------------------------------------

mdf::Version WrittenVersion(const mdf::WriterOptions& options)
{
    const TempFile file;
    {
        auto writer = mdf::Writer::Create(file.Path(), options);
        writer.Finalize();
    }
    return mdf::File::Open(file.Path()).Version();
}

TEST(Writer, VersionSelection)
{
    EXPECT_EQ(WrittenVersion({}), mdf::Version{410});
    EXPECT_EQ(WrittenVersion({.compression = {.algorithm = CompressionAlgorithm::Deflate}}), mdf::Version{410});
    EXPECT_EQ(WrittenVersion({.compression = {.algorithm = CompressionAlgorithm::Zstd}}), mdf::Version{430});
    EXPECT_EQ(WrittenVersion({.compression = {.algorithm = CompressionAlgorithm::Lz4}}), mdf::Version{430});
    EXPECT_EQ(WrittenVersion({.version = mdf::Version{400}}), mdf::Version{400});
    EXPECT_EQ(WrittenVersion({.version = mdf::Version{420}}), mdf::Version{420});
    for (const std::uint16_t v : std::initializer_list<std::uint16_t>{300, 301, 310, 320, 330, 400, 410, 411, 420, 430}) {
        EXPECT_EQ(WrittenVersion({.version = mdf::Version{v}}), mdf::Version{v});
    }
}

TEST(Writer, EveryVersionRoundTrips)
{
    for (const std::uint16_t v : std::initializer_list<std::uint16_t>{300, 301, 310, 320, 330, 400, 410, 411, 420, 430}) {
        const TempFile file(v < 400 ? ".mdf" : ".mf4");
        const auto start = mdf::TimePoint{std::chrono::nanoseconds{1'700'000'000'000'000'000}};
        {
            auto writer = mdf::Writer::Create(file.Path(), {.version = mdf::Version{v}});
            writer.SetStartTime(start);
            writer.SetAuthor("me");
            auto group = writer.AddChannelGroup("g");
            const auto t = group.AddChannel(ChannelSpec::Time());
            const auto x = group.AddChannel(ChannelSpec::Numeric("x", mdf::DataType::SignedLe, 16));
            const auto y = group.AddChannel(ChannelSpec::Numeric(
                "y", v >= 310 ? mdf::DataType::UnsignedBe : mdf::DataType::UnsignedLe, 32));
            for (int i = 0; i < 100; ++i) {
                group.SetValue(t, 0.01 * i);
                group.SetValue(x, -i);
                group.SetValue(y, 1000 + i);
                group.AppendRecord();
            }
            writer.Finalize();
        }
        mdf::test::RecordingLogger log;
        const auto f = mdf::File::Open(file.Path(), {.logger = &log});
        EXPECT_EQ(f.Version().number, v);
        EXPECT_EQ(f.Header().Author(), "me");
        EXPECT_EQ(f.FindChannel("x")->ReadRaw()[99], -99.0) << v;
        EXPECT_EQ(f.FindChannel("y")->ReadRaw()[99], 1099.0) << v;
        EXPECT_DOUBLE_EQ(f.FindChannel("time")->ReadPhysical()[50], 0.5);
        if (v >= 320) { // MDF 3 before 3.20 stores the start time to the second, as local time
            EXPECT_EQ(f.Header().StartTime(), start) << v;
        }
        EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U) << v;
    }
}

TEST(Writer, OldMdf3VersionsRejectBigEndianValues)
{
    const TempFile file(".mdf");
    auto writer = mdf::Writer::Create(file.Path(), {.version = mdf::Version{301}});
    auto group = writer.AddChannelGroup("g");
    try {
        (void)group.AddChannel(ChannelSpec::Numeric("be", mdf::DataType::FloatBe, 64));
        ADD_FAILURE() << "accepted";
    } catch (const mdf::Error& e) {
        EXPECT_EQ(e.code(), mdf::errc::InvalidArgument) << e.what();
    }
}

TEST(Writer, InvalidOptionsAreRejectedBeforeCreatingTheFile)
{
    const TempFile file;
    const auto expect = [&](const mdf::WriterOptions& options, mdf::errc code) {
        try {
            (void)mdf::Writer::Create(file.Path(), options);
            ADD_FAILURE() << "accepted";
        } catch (const mdf::Error& e) {
            EXPECT_EQ(e.code(), code) << e.what();
        }
        EXPECT_FALSE(std::filesystem::exists(file.Path()));
    };
    expect({.version = mdf::Version{420}, .compression = {.algorithm = CompressionAlgorithm::Zstd}},
           mdf::errc::InvalidArgument);
    expect({.version = mdf::Version{400}, .compression = {.algorithm = CompressionAlgorithm::Deflate}},
           mdf::errc::InvalidArgument);
    expect({.version = mdf::Version{440}}, mdf::errc::InvalidArgument);
    expect({.version = mdf::Version{290}}, mdf::errc::InvalidArgument);
    expect({.version = mdf::Version{305}}, mdf::errc::InvalidArgument);
    expect({.version = mdf::Version{415}}, mdf::errc::InvalidArgument);
    expect({.version = mdf::Version{320}, .layout = mdf::DataLayout::Column}, mdf::errc::InvalidArgument);
    expect({.version = mdf::Version{330}, .compression = {.algorithm = CompressionAlgorithm::Deflate}},
           mdf::errc::InvalidArgument);
    expect({.blockSize = 0}, mdf::errc::InvalidArgument);
}

TEST(Writer, CannotCreateInMissingDirectory)
{
    try {
        (void)mdf::Writer::Create(std::filesystem::temp_directory_path() / "mdflib-missing-dir" / "x.mf4");
        FAIL();
    } catch (const mdf::Error& e) {
        EXPECT_EQ(e.code(), std::errc::no_such_file_or_directory) << e.what();
    }
}

// --- metadata ---------------------------------------------------------------------

TEST(Writer, HeaderAndHistory)
{
    const TempFile file;
    const auto start = mdf::TimePoint(std::chrono::nanoseconds(1'700'000'000'123'456'789LL));
    {
        auto writer = mdf::Writer::Create(file.Path(), {.programId = "UnitTestProgram"});
        writer.SetStartTime(start, true);
        writer.SetTimezone(std::chrono::minutes(60), std::chrono::minutes(60));
        writer.SetComment("road <test> & more");
        writer.SetAuthor("Jane");
        writer.SetDepartment("R&D");
        writer.SetProject("P1");
        writer.SetSubject("Car 7");
        writer.SetProperty("custom", "x");
        writer.SetProperty("custom", "y"); // replaces
        writer.Finalize();
    }
    const auto f = mdf::File::Open(file.Path());
    EXPECT_EQ(f.ProgramId(), "UnitTest") << "8 characters";
    const auto h = f.Header();
    EXPECT_EQ(h.StartTime(), start);
    EXPECT_TRUE(h.IsLocalTime());
    EXPECT_EQ(h.TimezoneOffset(), std::chrono::minutes(60));
    EXPECT_EQ(h.Comment(), "road <test> & more");
    EXPECT_EQ(h.Author(), "Jane");
    EXPECT_EQ(h.Department(), "R&D");
    EXPECT_EQ(h.Project(), "P1");
    EXPECT_EQ(h.Subject(), "Car 7");
    EXPECT_EQ(h.Property("custom"), "y");
    ASSERT_EQ(f.History().size(), 1U);
    EXPECT_EQ(f.History()[0].ToolId(), "mdflib");
    EXPECT_EQ(f.History()[0].ToolVersion(), mdf::LibraryVersion());
    EXPECT_EQ(f.DataGroupCount(), 0U);
}

TEST(Writer, AllConversionTypesRoundTrip)
{
    const TempFile file;
    {
        auto writer = mdf::Writer::Create(file.Path());
        auto g = writer.AddChannelGroup();
        const auto add = [&](std::string name, ConversionSpec cc, DataType type = DataType::SignedLe) {
            auto spec = ChannelSpec::Numeric(std::move(name), type, 32);
            spec.conversion = std::move(cc);
            return g.AddChannel(spec);
        };
        const double rational[] = {0, 2, 0, 0, 1, 1};
        const std::pair<double, double> table[] = {{0, 100}, {10, 200}};
        const ConversionSpec::Range ranges[] = {{0, 10, 1}, {10, 20, 2}};
        const ConversionSpec::TextRange text_ranges[] = {{0, 10, "low"}, {10, 20, "high"}};
        add("rational", ConversionSpec::Rational(rational));
        add("formula", ConversionSpec::Algebraic("X * X + 1"));
        add("interp", ConversionSpec::Table(table, true));
        add("nearest", ConversionSpec::Table(table, false));
        add("range", ConversionSpec::RangeToValue(ranges, -1));
        add("range_text", ConversionSpec::RangeToText(text_ranges, std::nullopt));
        auto text_channel = ChannelSpec::Text("text", 8);
        const std::pair<std::string, double> text_values[] = {{"one", 1}, {"two", 2}};
        text_channel.conversion = ConversionSpec::TextToValue(text_values, 0);
        const auto t2v = g.AddChannel(text_channel);
        auto text2 = ChannelSpec::Text("text2", 8);
        const std::pair<std::string, std::optional<std::string>> translations[] = {{"one", "eins"}, {"two", {}}};
        text2.conversion = ConversionSpec::TextToText(translations, "?");
        const auto t2t = g.AddChannel(text2);

        for (const std::int64_t x : {0, 3, 10, 15, 25}) {
            for (std::size_t c = 0; c < 6; ++c) {
                g.SetInteger(c, x);
            }
            g.SetText(t2v, x == 3 ? "two" : "one");
            g.SetText(t2t, x == 3 ? "two" : x == 0 ? "one" : "zz");
            g.AppendRecord();
        }
        writer.Finalize();
    }
    const auto f = mdf::File::Open(file.Path());
    const auto phys = [&](std::string_view name) { return f.FindChannel(name)->ReadPhysical(); };
    EXPECT_EQ(phys("rational"), (std::vector<double>{0, 1.5, 20.0 / 11.0, 30.0 / 16.0, 50.0 / 26.0}));
    EXPECT_EQ(phys("formula"), (std::vector<double>{1, 10, 101, 226, 626}));
    EXPECT_EQ(phys("interp"), (std::vector<double>{100, 130, 200, 200, 200}));
    EXPECT_EQ(phys("nearest"), (std::vector<double>{100, 100, 200, 200, 200}));
    EXPECT_EQ(phys("range"), (std::vector<double>{1, 1, 1, 2, -1})) << "integer channel: inclusive upper bound";
    EXPECT_EQ(f.FindChannel("range_text")->ReadText(), (std::vector<std::string>{"low", "low", "low", "high", ""}));
    EXPECT_EQ(phys("text"), (std::vector<double>{1, 2, 1, 1, 1}));
    EXPECT_EQ(f.FindChannel("text2")->ReadText(), (std::vector<std::string>{"eins", "two", "?", "?", "?"}));
    EXPECT_EQ(f.FindChannel("formula")->Conversion()->Formula(), "X * X + 1");
}

// --- value handling -----------------------------------------------------------------

TEST(Writer, SaturationAndRounding)
{
    const TempFile file;
    {
        auto writer = mdf::Writer::Create(file.Path());
        auto g = writer.AddChannelGroup();
        const auto u8 = g.AddChannel(ChannelSpec::Numeric("u8", DataType::UnsignedLe, 8));
        const auto i8 = g.AddChannel(ChannelSpec::Numeric("i8", DataType::SignedLe, 8));
        const auto i3 = g.AddChannel(ChannelSpec::Numeric("i3", DataType::SignedLe, 3));
        const auto values = {-1.0, 2.5, 300.0, std::numeric_limits<double>::quiet_NaN(), -200.0, 1e300};
        for (const double v : values) {
            g.SetValue(u8, v);
            g.SetValue(i8, v);
            g.SetValue(i3, v);
            g.AppendRecord();
        }
        g.SetInteger(u8, -5);
        g.SetInteger(i8, 1000);
        g.SetUnsigned(i3, 99);
        g.AppendRecord();
        writer.Finalize();
    }
    const auto f = mdf::File::Open(file.Path());
    EXPECT_EQ(f.FindChannel("u8")->ReadRaw(), (std::vector<double>{0, 3, 255, 0, 0, 255, 0}));
    EXPECT_EQ(f.FindChannel("i8")->ReadRaw(), (std::vector<double>{-1, 3, 127, 0, -128, 127, 127}));
    EXPECT_EQ(f.FindChannel("i3")->ReadRaw(), (std::vector<double>{-1, 3, 3, 0, -4, 3, 3}));
}

TEST(Writer, AppendRecordWithValues)
{
    const TempFile file;
    {
        auto writer = mdf::Writer::Create(file.Path());
        auto g = writer.AddChannelGroup();
        (void)g.AddChannel(ChannelSpec::VirtualTime(0.1));
        (void)g.AddChannel(ChannelSpec::Numeric("a", DataType::FloatLe, 64));
        (void)g.AddChannel(ChannelSpec::Text("s", 4));
        (void)g.AddChannel(ChannelSpec::Numeric("b", DataType::SignedLe, 16));
        const double row1[] = {1.5, -3};
        const double row2[] = {2.5, 7};
        g.AppendRecord(row1);
        g.AppendRecord(row2);
        const double wrong[] = {1};
        EXPECT_THROW(g.AppendRecord(wrong), mdf::Error);
        writer.Finalize();
    }
    const auto f = mdf::File::Open(file.Path());
    EXPECT_EQ(f.FindChannel("a")->ReadRaw(), (std::vector<double>{1.5, 2.5}));
    EXPECT_EQ(f.FindChannel("b")->ReadRaw(), (std::vector<double>{-3, 7}));
    EXPECT_EQ(f.FindChannel("time")->ReadPhysical(), (std::vector<double>{0.0, 0.1}));
}

TEST(Writer, TextTruncationKeepsWholeCharacters)
{
    const TempFile file;
    {
        auto writer = mdf::Writer::Create(file.Path());
        auto g = writer.AddChannelGroup();
        const auto utf8 = g.AddChannel(ChannelSpec::Text("utf8", 5));
        auto spec16 = ChannelSpec::Text("utf16", 6);
        spec16.dataType = DataType::StringUtf16Le;
        const auto utf16 = g.AddChannel(spec16);
        auto latin = ChannelSpec::Text("latin", 4);
        latin.dataType = DataType::StringLatin1;
        const auto lat = g.AddChannel(latin);
        g.SetText(utf8, "\xC3\xA4\xC3\xB6\xC3\xBC"); // äöü (6 bytes) in 5 bytes -> äö
        g.SetText(utf16, "ab\xF0\x9F\x98\x80");      // a b + surrogate pair in 6 bytes -> ab
        g.SetText(lat, "x\xE2\x82\xAC\xC3\xA4");     // € is not Latin-1 -> '?'
        g.AppendRecord();
        writer.Finalize();
    }
    const auto f = mdf::File::Open(file.Path());
    EXPECT_EQ(f.FindChannel("utf8")->ReadText()[0], "\xC3\xA4\xC3\xB6");
    EXPECT_EQ(f.FindChannel("utf16")->ReadText()[0], "ab");
    EXPECT_EQ(f.FindChannel("latin")->ReadText()[0], "x?\xC3\xA4");
}

TEST(Writer, SeveralGroupsInterleaved)
{
    const TempFile file;
    {
        auto writer = mdf::Writer::Create(file.Path(), {.blockSize = 64});
        auto fast = writer.AddChannelGroup("fast");
        auto slow = writer.AddChannelGroup("slow");
        const auto a = fast.AddChannel(ChannelSpec::Numeric("a", DataType::UnsignedLe, 32));
        const auto b = slow.AddChannel(ChannelSpec::Numeric("b", DataType::UnsignedLe, 16));
        auto empty = writer.AddChannelGroup("empty");
        (void)empty.AddChannel(ChannelSpec::Time());
        for (std::uint64_t i = 0; i < 1000; ++i) {
            fast.SetUnsigned(a, i);
            fast.AppendRecord();
            if (i % 10 == 0) {
                slow.SetUnsigned(b, i / 10);
                slow.AppendRecord();
            }
        }
        writer.Finalize();
    }
    const auto f = mdf::File::Open(file.Path());
    ASSERT_EQ(f.DataGroupCount(), 3U);
    const auto a = f.FindChannel("a")->ReadRaw();
    const auto b = f.FindChannel("b")->ReadRaw();
    ASSERT_EQ(a.size(), 1000U);
    ASSERT_EQ(b.size(), 100U);
    EXPECT_EQ(a[999], 999.0);
    EXPECT_EQ(b[99], 99.0);
    EXPECT_TRUE(f.FindChannel("time")->ReadRaw().empty());
}

TEST(Writer, VirtualOnlyGroup)
{
    const TempFile file;
    {
        auto writer = mdf::Writer::Create(file.Path());
        auto g = writer.AddChannelGroup();
        (void)g.AddChannel(ChannelSpec::VirtualTime(0.001));
        for (int i = 0; i < 5; ++i) {
            g.AppendRecord();
        }
        writer.Finalize();
    }
    EXPECT_EQ(mdf::File::Open(file.Path()).FindChannel("time")->ReadPhysical(),
              (std::vector<double>{0.0, 0.001, 0.002, 0.003, 0.004}));
}

// --- errors and lifecycle -----------------------------------------------------------

TEST(Writer, InvalidChannelSpecsAreRejected)
{
    const TempFile file;
    auto writer = mdf::Writer::Create(file.Path());
    auto g = writer.AddChannelGroup();
    const auto rejects = [&](ChannelSpec spec) {
        try {
            (void)g.AddChannel(spec);
            ADD_FAILURE() << "accepted " << spec.name;
        } catch (const mdf::Error& e) {
            EXPECT_EQ(e.code(), mdf::errc::InvalidArgument) << e.what();
        }
    };
    rejects(ChannelSpec::Numeric("", DataType::UnsignedLe, 8));
    rejects(ChannelSpec::Numeric("f24", DataType::FloatLe, 24));
    rejects(ChannelSpec::Numeric("u0", DataType::UnsignedLe, 0));
    rejects(ChannelSpec::Numeric("u65", DataType::UnsignedLe, 65));
    auto odd = ChannelSpec::Text("odd");
    odd.bitCount = 12;
    rejects(odd);
    auto virt = ChannelSpec::VirtualTime(1.0);
    virt.bitCount = 8;
    rejects(virt);
    auto vlsd_number = ChannelSpec::Numeric("n", DataType::FloatLe, 64);
    vlsd_number.type = mdf::ChannelType::VariableLength;
    rejects(vlsd_number);
    auto bad_cc = ChannelSpec::Numeric("cc", DataType::FloatLe, 64);
    bad_cc.conversion = ConversionSpec{.type = mdf::ConversionType::Linear, .values = {1.0}};
    rejects(bad_cc);
    bad_cc.conversion = ConversionSpec::Algebraic("X +");
    rejects(bad_cc);
    auto mlsd = ChannelSpec::Numeric("m", DataType::FloatLe, 64);
    mlsd.type = mdf::ChannelType::MaximumLength;
    rejects(mlsd);
}

TEST(Writer, MisuseIsReported)
{
    const TempFile file;
    auto writer = mdf::Writer::Create(file.Path());
    auto g = writer.AddChannelGroup();
    const auto x = g.AddChannel(ChannelSpec::Numeric("x", DataType::FloatLe, 64));
    const auto s = g.AddChannel(ChannelSpec::Text("s"));
    g.AppendRecord();

    const auto code = [](auto&& f) {
        try {
            f();
        } catch (const mdf::Error& e) {
            return e.code();
        }
        return std::error_code{};
    };
    EXPECT_EQ(code([&] { (void)g.AddChannel(ChannelSpec::Time()); }), mdf::errc::InvalidArgument)
        << "after the first record";
    EXPECT_EQ(code([&] { g.SetText(x, "a"); }), mdf::errc::InvalidArgument);
    EXPECT_EQ(code([&] { g.SetValue(s, 1.0); }), mdf::errc::InvalidArgument);
    EXPECT_EQ(code([&] { g.SetInvalid(x, true); }), mdf::errc::InvalidArgument);
    EXPECT_EQ(code([&] { g.SetValue(7, 1.0); }), mdf::errc::OutOfRange);

    writer.Finalize();
    writer.Finalize(); // no-op
    EXPECT_EQ(code([&] { g.AppendRecord(); }), mdf::errc::InvalidArgument) << "after Finalize";
    EXPECT_EQ(code([&] { (void)writer.AddChannelGroup(); }), mdf::errc::InvalidArgument);
}

TEST(Writer, DestructorFinalizes)
{
    const TempFile file;
    {
        auto writer = mdf::Writer::Create(file.Path());
        auto g = writer.AddChannelGroup();
        const auto x = g.AddChannel(ChannelSpec::Numeric("x", DataType::FloatLe, 64));
        g.SetValue(x, 42.0);
        g.AppendRecord();
        auto moved = std::move(writer); // ownership moves with the writer
    }
    EXPECT_EQ(FileId(file.Path()), "MDF     ");
    EXPECT_EQ(mdf::File::Open(file.Path()).FindChannel("x")->ReadRaw(), (std::vector<double>{42.0}));
}

TEST(Writer, CancellationLeavesFileUnfinalized)
{
    const TempFile file;
    RecordingLogger log;
    std::stop_source stop;
    {
        auto writer = mdf::Writer::Create(file.Path(), {.blockSize = 64, .logger = &log, .stop = stop.get_token()});
        auto g = writer.AddChannelGroup();
        const auto x = g.AddChannel(ChannelSpec::Numeric("x", DataType::FloatLe, 64));
        for (int i = 0; i < 20; ++i) {
            g.SetValue(x, i);
            g.AppendRecord();
        }
        stop.request_stop();
        EXPECT_THROW(
            {
                for (int i = 0; i < 20; ++i) {
                    g.AppendRecord();
                }
            },
            mdf::OperationCancelled);
        EXPECT_THROW(writer.Finalize(), mdf::Error) << "failed writer cannot finalize";
    }
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Error), 0U) << "destructor does not retry";
    EXPECT_EQ(FileId(file.Path()), "UnFinMF ");

    RecordingLogger read_log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &read_log});
    EXPECT_FALSE(f.IsFinalized());
    EXPECT_EQ(f.DataGroupCount(), 0U);
    EXPECT_EQ(read_log.Count("not finalized", mdf::Severity::Warning), 1U);
}

TEST(Writer, IncompressibleBlocksAreStoredPlain)
{
    const TempFile file;
    std::vector<std::byte> noise(256);
    std::uint32_t seed = 12345;
    {
        auto writer = mdf::Writer::Create(file.Path(), {.compression = {.algorithm = CompressionAlgorithm::Zstd}});
        auto g = writer.AddChannelGroup();
        const auto b = g.AddChannel(ChannelSpec::Bytes("noise", 256));
        for (int r = 0; r < 64; ++r) {
            for (auto& v : noise) {
                seed = seed * 1103515245U + 12345U;
                v = static_cast<std::byte>(seed >> 24U);
            }
            g.SetBytes(b, noise);
            g.AppendRecord();
        }
        writer.Finalize();
    }
    const auto f = mdf::File::Open(file.Path());
    const auto values = f.FindChannel("noise")->ReadBytes();
    ASSERT_EQ(values.size(), 64U);
    EXPECT_EQ(values.back(), noise);
}

} // namespace
