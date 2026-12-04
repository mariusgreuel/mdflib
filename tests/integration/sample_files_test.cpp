//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// Interoperability: files written by other tools (see tests/data/README.md).

#include <mdf/mdf.hpp>

#include "support/recording_logger.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <numbers>

namespace {

using mdf::test::RecordingLogger;

std::filesystem::path DataFile(std::string_view name)
{
    return std::filesystem::path(MDF_TEST_DATA_DIR) / name;
}

/// Checks `channel` against f(2*pi*t) quantized with `factor` for an integer
/// type with `bits` bits (values outside the range wrap, as in the file).
void ExpectQuantized(const mdf::File& file, std::string_view time_name, std::string_view name, double (*f)(double),
                     double factor, int bits)
{
    const auto time = file.FindChannel(time_name)->ReadPhysical();
    const auto values = file.FindChannel(name)->ReadPhysical();
    ASSERT_EQ(values.size(), time.size());
    const double limit = std::ldexp(1.0, bits - 1);
    std::size_t checked = 0;
    for (std::size_t i = 0; i < values.size(); ++i) {
        const double expected = f(2.0 * std::numbers::pi * time[i]);
        if (std::abs(expected / factor) >= limit - 1.0) {
            continue; // overflowed in the file
        }
        EXPECT_NEAR(values[i], expected, factor) << name << " sample " << i;
        ++checked;
    }
    EXPECT_GT(checked, values.size() * 9 / 10) << name;
}

TEST(SampleFiles, SinCos410)
{
    RecordingLogger log;
    const auto file = mdf::File::Open(DataFile("compare_sincos_410_expected.mf4"), {.logger = &log});
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
    ASSERT_EQ(file.DataGroupCount(), 2U);

    const auto t1 = file.FindChannel("Time_1ms")->ReadPhysical();
    ASSERT_EQ(t1.size(), 1000U);
    for (std::size_t i = 0; i < t1.size(); ++i) {
        EXPECT_NEAR(t1[i], static_cast<double>(i) * 1e-3, 1e-9);
    }
    const auto t10 = file.FindChannel("Time_10ms")->ReadPhysical();
    ASSERT_EQ(t10.size(), 100U);
    EXPECT_NEAR(t10.back(), 0.99, 1e-9);

    ExpectQuantized(file, "Time_1ms", "Sin_1ms", std::sin, 1.0 / 16, 8);
    ExpectQuantized(file, "Time_1ms", "Cos_1ms", std::cos, 1.0 / 128, 8);
    ExpectQuantized(file, "Time_10ms", "Sin_10ms", std::sin, 1.0 / 1024, 16);
    ExpectQuantized(file, "Time_10ms", "Cos_10ms", std::cos, 1.0 / 65536, 32);

    // Overflow in the file: cos(0) = 1.0 / (1/128) = 128 does not fit INT8.
    EXPECT_EQ(file.FindChannel("Cos_1ms")->ReadRaw({0, 1})[0], -128.0);

    // Streaming gives the same values as range reads.
    const auto group = file.DataGroup(0).ChannelGroup(0);
    mdf::SampleReader reader(group, {*group.FindChannel("Sin_1ms")}, {}, 333);
    std::vector<double> streamed;
    while (reader.Next()) {
        streamed.insert(streamed.end(), reader.Physical(0).begin(), reader.Physical(0).end());
    }
    EXPECT_EQ(streamed, file.FindChannel("Sin_1ms")->ReadPhysical());
}

TEST(SampleFiles, SinCos330)
{
    RecordingLogger log;
    const auto file = mdf::File::Open(DataFile("compare_sincos_330_expected.dat"), {.logger = &log});
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
    EXPECT_EQ(file.Version().number, 330);
    ASSERT_EQ(file.DataGroupCount(), 2U);
    EXPECT_EQ(file.Header().Comment(), "MDF Test");
    // Same start as the MDF 4.10 twin: 2000-06-01 17:00 UTC, UTC offset -6 h.
    EXPECT_EQ(file.Header().StartTime().time_since_epoch(), std::chrono::seconds(959'878'800));
    EXPECT_EQ(file.Header().TimezoneOffset(), std::chrono::minutes(-360));

    const auto t1 = file.FindChannel("Time_1ms")->ReadPhysical();
    ASSERT_EQ(t1.size(), 1000U);
    for (std::size_t i = 0; i < t1.size(); ++i) {
        EXPECT_NEAR(t1[i], static_cast<double>(i) * 1e-3, 1e-9);
    }
    EXPECT_EQ(file.FindChannel("Time_10ms")->ReadPhysical().size(), 100U);
    ExpectQuantized(file, "Time_1ms", "Sin_1ms", std::sin, 1.0 / 16, 8);
    ExpectQuantized(file, "Time_1ms", "Cos_1ms", std::cos, 1.0 / 128, 8);
    ExpectQuantized(file, "Time_10ms", "Sin_10ms", std::sin, 1.0 / 1024, 16);
    ExpectQuantized(file, "Time_10ms", "Cos_10ms", std::cos, 1.0 / 65536, 32);

    // Identical values to the MDF 4.10 file written by the same tool.
    const auto mdf4 = mdf::File::Open(DataFile("compare_sincos_410_expected.mf4"));
    for (const auto* name : {"Sin_1ms", "Cos_1ms", "Sin_10ms", "Cos_10ms"}) {
        EXPECT_EQ(file.FindChannel(name)->ReadPhysical(), mdf4.FindChannel(name)->ReadPhysical()) << name;
    }
}

class SampleFilesMdf3 : public testing::TestWithParam<const char*>
{};

TEST_P(SampleFilesMdf3, MatchesMdf400)
{
    RecordingLogger log;
    const auto file = mdf::File::Open(DataFile(GetParam()), {.logger = &log});
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
    EXPECT_EQ(file.Header().Author(), "UnitTest:Author");
    EXPECT_EQ(file.Header().Department(), "UnitTest:Organization");
    EXPECT_EQ(file.Header().Comment(), "UnitTest:Comment");

    const auto mdf4 = mdf::File::Open(DataFile("compare_mdf_400_expected.mf4"));
    const auto group = file.DataGroup(0).ChannelGroup(0);
    const auto group4 = mdf4.DataGroup(0).ChannelGroup(0);
    ASSERT_EQ(group.SampleCount(), 32U);
    ASSERT_EQ(group.ChannelCount(), group4.ChannelCount());
    for (std::size_t i = 0; i < group.ChannelCount(); ++i) {
        const auto ch = group.Channel(i);
        const auto ch4 = group4.Channel(i);
        EXPECT_EQ(ch.Name(), ch4.Name());
        EXPECT_EQ(ch.Unit(), ch4.Unit()) << ch.Name();
        EXPECT_EQ(ch.DataType(), ch4.DataType()) << ch.Name();
        EXPECT_EQ(ch.ReadText(), ch4.ReadText()) << ch.Name();
    }
}

INSTANTIATE_TEST_SUITE_P(, SampleFilesMdf3,
                         testing::Values("compare_mdf_310_expected.dat", "compare_mdf_330_expected.dat"));

TEST(SampleFiles, Mdf310StartTimeFromStrings)
{
    // MDF 3.10 has no time stamp; the date/time strings hold local time.
    const auto file = mdf::File::Open(DataFile("compare_mdf_310_expected.dat"));
    EXPECT_TRUE(file.Header().IsLocalTime());
    EXPECT_EQ(file.Header().StartTime().time_since_epoch(), std::chrono::seconds(959'860'800)); // 2000-06-01 12:00
}

TEST(SampleFiles, Mdf400)
{
    RecordingLogger log;
    const auto file = mdf::File::Open(DataFile("compare_mdf_400_expected.mf4"), {.logger = &log});
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
    const auto group = file.DataGroup(0).ChannelGroup(0);
    ASSERT_EQ(group.SampleCount(), 32U);

    // The writer filled each integer channel with a linear sequence.
    for (std::size_t i = 0; i < 32; ++i) {
        const auto k = static_cast<double>(i + 1);
        EXPECT_EQ(file.FindChannel("My_Variable_s8")->ReadRaw()[i], k);
        EXPECT_EQ(file.FindChannel("My_Variable_s16")->ReadRaw()[i], 2 * k);
        EXPECT_EQ(file.FindChannel("My_Variable_s32")->ReadRaw()[i], 4 * k);
        EXPECT_EQ(file.FindChannel("My_Variable_s64")->ReadRaw()[i], 8 * k);
        EXPECT_EQ(file.FindChannel("My_Variable_u16")->ReadRaw()[i], 34 + 2 * static_cast<double>(i));
        EXPECT_NEAR(file.FindChannel("time")->ReadPhysical()[i], 0.01 * static_cast<double>(i), 1e-12);
    }
    // u8 has a linear conversion with factor 0.5 ("Times2").
    const auto u8 = file.FindChannel("My_Variable_u8");
    EXPECT_EQ(u8->ReadPhysical()[0], 0.5 * u8->ReadRaw()[0]);
    EXPECT_EQ(u8->Unit(), "x2");

    // Every channel of the file is readable.
    for (const auto& ch : group.Channels()) {
        EXPECT_EQ(ch.ReadText().size(), 32U) << ch.Name();
    }
}

} // namespace
