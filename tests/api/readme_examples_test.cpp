//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// The usage examples of README.md, compiled and run, so they stay correct.
// Keep this file in sync when the README examples change.

#include <mdf/mdf.hpp>

#include "support/mdf4_builder.hpp"
#include "support/temp_file.hpp"

#include <gtest/gtest.h>

#include <iostream>
#include <sstream>

namespace {

TEST(ReadmeExamples, WriteThenRead)
{
    const mdf::test::TempFile out(".mf4");

    // --- Writing ---
    {
        mdf::WriterOptions options;
        options.compression = {.algorithm = mdf::CompressionAlgorithm::Zstd}; // MDF 4.30, transposed

        auto writer = mdf::Writer::Create(out.Path(), options);
        writer.SetAuthor("me");
        auto group = writer.AddChannelGroup("10 ms");
        const auto t = group.AddChannel(mdf::ChannelSpec::Time());
        auto spec = mdf::ChannelSpec::Numeric("speed", mdf::DataType::SignedLe, 16, "km/h");
        spec.conversion = mdf::ConversionSpec::Linear(0.0, 0.01); // raw -> physical
        const auto speed = group.AddChannel(spec);

        for (int i = 0; i < 1000; ++i) {
            group.SetValue(t, i * 0.01);
            group.SetValue(speed, 3000 + i); // raw value
            group.AppendRecord();
        }
        writer.Finalize();
    }

    // --- Reading metadata and values ---
    std::ostringstream text_out;
    mdf::StreamLogger log(std::cerr);
    const auto file = mdf::File::Open(out.Path(), {.logger = &log});

    text_out << "MDF " << file.VersionString() << ", author " << file.Header().Author() << '\n';
    for (const auto& dg : file.DataGroups()) {
        for (const auto& group : dg.ChannelGroups()) {
            for (const auto& channel : group.Channels()) {
                text_out << channel.Name() << " [" << channel.Unit() << "]\n";
            }
        }
    }
    EXPECT_EQ(text_out.str(), "MDF 4.30, author me\ntime [s]\nspeed [km/h]\n");

    const auto speed = file.FindChannel("speed");
    ASSERT_TRUE(speed);
    const std::vector<double> values = speed->ReadPhysical();
    const std::vector<double> raw = speed->ReadRaw({.first = 100, .count = 50});
    const std::vector<std::string> text = speed->ReadText({0, 10});
    EXPECT_EQ(values.size(), 1000U);
    EXPECT_DOUBLE_EQ(values[1], 30.01);
    EXPECT_EQ(raw.front(), 3100.0);
    EXPECT_EQ(text[0], "30");

    // --- Time ranges and streaming ---
    const auto group = file.DataGroup(0).ChannelGroup(0);
    const mdf::SampleRange range = group.FindSampleRange(1.0, 2.0); // master in [1 s, 2 s)
    EXPECT_EQ(range.first, 100U);
    EXPECT_EQ(range.count, 100U);

    mdf::SampleReader reader(group, {*group.Master(), *group.FindChannel("speed")}, range);
    std::stop_source stop;
    std::size_t seen = 0;
    while (reader.Next(stop.get_token())) {
        const std::span<const double> t = reader.Physical(0);
        const std::span<const double> v = reader.Physical(1);
        for (std::size_t i = 0; i < reader.ChunkSampleCount(); ++i) {
            EXPECT_NEAR(v[i], 30.0 + t[i], 1e-9);
        }
        seen += reader.ChunkSampleCount();
    }
    EXPECT_EQ(seen, 100U);
}

TEST(ReadmeExamples, ArraysAndStructures)
{
    // map[2][3] (uint8, value 10 i + j) and a structure "status" with two uint8 members.
    mdf::test::Mdf4Builder b(420);
    const auto ca = b.Ca({.byteBase = 1, .dims = {2, 3}});
    const auto second = b.Cn({.name = b.Tx("second"), .byteOffset = 7, .bitCount = 8});
    const auto first = b.Cn({.next = second, .name = b.Tx("first"), .byteOffset = 6, .bitCount = 8});
    const auto status = b.Cn({.composition = first, .name = b.Tx("status"), .dataType = 10, .byteOffset = 6,
                              .bitCount = 16});
    const auto map = b.Cn({.next = status, .composition = ca, .name = b.Tx("map"), .bitCount = 8});
    const auto cg = b.Cg({.cnFirst = map, .cycleCount = 1, .dataBytes = 8});
    const std::byte record[] = {std::byte{0},  std::byte{1},  std::byte{2}, std::byte{10},
                                std::byte{11}, std::byte{12}, std::byte{7}, std::byte{8}};
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .data = b.Dt(record)})});
    const mdf::test::TempFile out(b.Bytes(), ".mf4");
    const auto file = mdf::File::Open(out.Path());

    // --- Arrays, structures and column storage ---
    std::ostringstream text_out;
    const auto map_ch = file.FindChannel("map");
    if (const auto array = map_ch->Array()) {
        EXPECT_EQ(array->dimensions, (std::vector<std::uint64_t>{2, 3}));
        const std::uint64_t indices[] = {1, 2};
        const std::vector<double> values = map_ch->Element(indices).ReadPhysical();
        EXPECT_EQ(values, std::vector<double>{12});
    }
    for (const auto& member : file.FindChannel("status")->Members()) {
        text_out << member.Name() << ' ' << member.ReadRaw().size() << '\n';
    }
    EXPECT_EQ(text_out.str(), "first 1\nsecond 1\n");
}

} // namespace
