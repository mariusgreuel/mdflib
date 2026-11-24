// Interoperability: files written by other tools (see tests/data/README.md).

#include <mdf/mdf.hpp>

#include "support/recording_logger.hpp"

#include <gtest/gtest.h>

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
