//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// ChannelGroup::FindSampleRange with monotonic, plateaued, virtual and
// non-monotonic masters.

#include <mdf/mdf.hpp>

#include "support/recording_logger.hpp"
#include "support/temp_file.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <limits>
#include <stop_token>

namespace mdf {

// Found by argument-dependent lookup from the gtest macros.
bool operator==(const SampleRange& a, const SampleRange& b)
{
    return a.first == b.first && a.count == b.count;
}

std::ostream& operator<<(std::ostream& os, const SampleRange& r)
{
    return os << "{" << r.first << ", " << r.count << "}";
}

} // namespace mdf

namespace {

using mdf::ChannelSpec;
using mdf::DataType;
using mdf::SampleRange;
using mdf::test::RecordingLogger;
using mdf::test::TempFile;

/// One group with a float64 master filled by `time(i)` and a counter.
void WriteFile(const std::filesystem::path& path, std::size_t n, const std::function<double(std::size_t)>& time,
               mdf::WriterOptions options = {})
{
    options.blockSize = 4096; // many data blocks
    auto writer = mdf::Writer::Create(path, options);
    auto g = writer.AddChannelGroup("g");
    (void)g.AddChannel(ChannelSpec::Time());
    (void)g.AddChannel(ChannelSpec::Numeric("i", DataType::UnsignedLe, 32));
    for (std::size_t i = 0; i < n; ++i) {
        g.AppendRecord(std::vector<double>{time(i), static_cast<double>(i)});
    }
    writer.Finalize();
}

class MonotonicMaster : public testing::TestWithParam<mdf::WriterOptions>
{};

TEST_P(MonotonicMaster, BinarySearch)
{
    const TempFile file;
    WriteFile(file.Path(), 10000, [](std::size_t i) { return 0.001 * static_cast<double>(i); }, GetParam());
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    const auto g = f.DataGroup(0).ChannelGroup(0);

    EXPECT_EQ(g.FindSampleRange(1.0, 2.0), (SampleRange{1000, 1000}));
    EXPECT_EQ(g.FindSampleRange(0.9995, 1.0005), (SampleRange{1000, 1}));
    EXPECT_EQ(g.FindSampleRange(-5.0, 0.0105), (SampleRange{0, 11}));
    EXPECT_EQ(g.FindSampleRange(9.5, 100.0), (SampleRange{9500, 500}));
    EXPECT_EQ(g.FindSampleRange(-1.0, 100.0), (SampleRange{0, 10000}));
    EXPECT_EQ(g.FindSampleRange(20.0, 30.0), (SampleRange{10000, 0}));
    EXPECT_EQ(g.FindSampleRange(-2.0, -1.0), (SampleRange{0, 0}));
    EXPECT_EQ(g.FindSampleRange(5.0, 5.0), (SampleRange{5000, 0})); // empty: insertion point
    EXPECT_EQ(g.FindSampleRange(6.0, 5.0), (SampleRange{6000, 0}));
    EXPECT_EQ(g.FindSampleRange(-std::numeric_limits<double>::infinity(), 0.5), (SampleRange{0, 500}));

    // The range reads exactly those samples.
    const auto r = g.FindSampleRange(2.5, 2.6);
    const auto ids = g.FindChannel("i")->ReadRaw(r);
    ASSERT_EQ(ids.size(), 100U);
    EXPECT_EQ(ids.front(), 2500.0);
    EXPECT_EQ(log.CountAtLeast(mdf::Severity::Warning), 0U);
}

INSTANTIATE_TEST_SUITE_P(, MonotonicMaster,
                         testing::Values(mdf::WriterOptions{},
                                         mdf::WriterOptions{.compression = {.algorithm = mdf::CompressionAlgorithm::Zstd}},
                                         mdf::WriterOptions{.version = mdf::Version{330}}));

TEST(FindSampleRange, PlateausAreIncludedCompletely)
{
    const TempFile file;
    WriteFile(file.Path(), 1000, [](std::size_t i) { return static_cast<double>(i / 10); });
    const auto f = mdf::File::Open(file.Path());
    const auto g = f.DataGroup(0).ChannelGroup(0);
    EXPECT_EQ(g.FindSampleRange(3.0, 4.0), (SampleRange{30, 10}));
    EXPECT_EQ(g.FindSampleRange(3.0, 3.5), (SampleRange{30, 10}));
    EXPECT_EQ(g.FindSampleRange(2.5, 3.0), (SampleRange{30, 0}));
}

TEST(FindSampleRange, VirtualMaster)
{
    const TempFile file;
    {
        auto writer = mdf::Writer::Create(file.Path());
        auto g = writer.AddChannelGroup();
        (void)g.AddChannel(ChannelSpec::VirtualTime(0.5, 10.0));
        const auto v = g.AddChannel(ChannelSpec::Numeric("v", DataType::UnsignedLe, 8));
        for (int i = 0; i < 100; ++i) {
            g.SetValue(v, i);
            g.AppendRecord();
        }
        writer.Finalize();
    }
    const auto f = mdf::File::Open(file.Path());
    EXPECT_EQ(f.DataGroup(0).ChannelGroup(0).FindSampleRange(20.0, 21.0), (SampleRange{20, 2}));
}

TEST(FindSampleRange, NonMonotonicMasterIsScanned)
{
    const TempFile file;
    // Sawtooth: 0..0.99 repeated ten times; plus a NaN case below.
    WriteFile(file.Path(), 1000, [](std::size_t i) { return 0.01 * static_cast<double>(i % 100); });
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    const auto g = f.DataGroup(0).ChannelGroup(0);
    EXPECT_EQ(g.FindSampleRange(0.5, 0.6), (SampleRange{50, 910})); // first hit 50, last 959
    EXPECT_EQ(log.Count("not monotonic", mdf::Severity::Warning), 1U);
    EXPECT_EQ(g.FindSampleRange(5.0, 6.0), (SampleRange{1000, 0}));
    EXPECT_EQ(log.Count("not monotonic", mdf::Severity::Warning), 2U); // each scan is reported

    const TempFile with_nan;
    WriteFile(with_nan.Path(), 100,
              [](std::size_t i) { return i == 50 ? std::numeric_limits<double>::quiet_NaN() : static_cast<double>(i); });
    const auto h = mdf::File::Open(with_nan.Path(), {.logger = &log});
    EXPECT_EQ(h.DataGroup(0).ChannelGroup(0).FindSampleRange(40.0, 60.0), (SampleRange{40, 20}));
    EXPECT_EQ(log.Count("not monotonic", mdf::Severity::Warning), 3U);
}

TEST(FindSampleRange, Errors)
{
    const TempFile file;
    WriteFile(file.Path(), 100, [](std::size_t i) { return static_cast<double>(i); });
    const auto f = mdf::File::Open(file.Path());
    const auto g = f.DataGroup(0).ChannelGroup(0);
    try {
        (void)g.FindSampleRange(std::nan(""), 1.0);
        ADD_FAILURE();
    } catch (const mdf::Error& e) {
        EXPECT_EQ(e.code(), mdf::errc::InvalidArgument);
    }
    std::stop_source stop;
    stop.request_stop();
    EXPECT_THROW((void)g.FindSampleRange(1.0, 2.0, stop.get_token()), mdf::OperationCancelled);

    const TempFile no_master;
    {
        auto writer = mdf::Writer::Create(no_master.Path());
        auto h = writer.AddChannelGroup();
        (void)h.AddChannel(ChannelSpec::Numeric("v", DataType::UnsignedLe, 8));
        h.AppendRecord();
        writer.Finalize();
    }
    const auto m = mdf::File::Open(no_master.Path());
    try {
        (void)m.DataGroup(0).ChannelGroup(0).FindSampleRange(0.0, 1.0);
        ADD_FAILURE();
    } catch (const mdf::Error& e) {
        EXPECT_EQ(e.code(), mdf::errc::InvalidArgument);
    }
}

} // namespace
