//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// Tests of the public metadata API. Files are assembled with the test-only
// Mdf4Builder (header-only, no library internals are linked).

#include <mdf/mdf.hpp>

#include "support/mdf4_builder.hpp"
#include "support/recording_logger.hpp"
#include "support/temp_file.hpp"

#include <gtest/gtest.h>

#include <chrono>

namespace {

using mdf::test::Mdf4Builder;
using mdf::test::RecordingLogger;
using mdf::test::TempFile;

std::vector<std::byte> SampleFile()
{
    Mdf4Builder b(410);
    const auto hd_md = b.Md("<HDcomment><TX>Road test</TX><common_properties>"
                            "<e name=\"author\">Jane</e><e name=\"department\">R&amp;D</e>"
                            "<e name=\"project\">P1</e><e name=\"subject\">Car 7</e><e name=\"custom\">x</e>"
                            "</common_properties></HDcomment>");
    const auto fh = b.Fh({.comment = b.Md("<FHcomment><TX>init</TX><tool_id>mdftest</tool_id>"
                                          "<tool_vendor>ACME</tool_vendor><tool_version>2.1</tool_version>"
                                          "<user_name>jd</user_name></FHcomment>"),
                          .timeNs = 1'000});
    const auto si = b.Si({.name = b.Tx("ECU"), .path = b.Tx("CAN1"), .type = 1, .busType = 2});

    const auto cc_time = b.Cc({.unit = b.Tx("s"), .type = 1, .values = {0.0, 0.001}});
    const auto cc_inner = b.Cc({.type = 1, .values = {0.0, 1.0}});
    const auto cc_states =
        b.Cc({.name = b.Tx("states"), .refs = {b.Tx("Off"), b.Tx("On"), cc_inner}, .type = 7, .values = {0, 1}});
    const auto cc_formula = b.Cc({.refs = {b.Tx("X*2+1")}, .type = 3});

    const auto cn_flag = b.Cn({.name = b.Tx("Flag"), .conversion = cc_states, .byteOffset = 10, .bitCount = 1});
    const auto cn_calc = b.Cn({.name = b.Tx("Calc"),
                               .conversion = cc_formula,
                               .unit = b.Tx("Nm"),
                               .dataType = 2,
                               .byteOffset = 12,
                               .bitCount = 32});
    const auto cn_speed = b.Cn({.name = b.Tx("Speed"),
                                .source = si,
                                .unit = b.Tx("km/h"),
                                .comment = b.Md("<CNcomment><TX>vehicle speed</TX></CNcomment>"),
                                .dataType = 4,
                                .byteOffset = 8,
                                .bitCount = 32,
                                .flags = 0x02 | 0x04,
                                .invalBitPos = 0,
                                .precision = 1});
    const auto cn_time =
        b.Cn({.name = b.Tx("time"), .conversion = cc_time, .type = 2, .syncType = 1, .dataType = 0, .bitCount = 64});
    b.Chain({cn_time, cn_speed, cn_flag, cn_calc});

    const auto cg2 = b.Cg({.acqName = b.Tx("Empty")});
    const auto cg1 = b.Cg({.next = cg2,
                           .cnFirst = cn_time,
                           .acqName = b.Tx("10ms"),
                           .acqSource = si,
                           .recordId = 1,
                           .cycleCount = 500,
                           .dataBytes = 16,
                           .invalBytes = 1});
    const auto dg2 = b.Dg({.comment = b.Tx("second")});
    const auto dg1 = b.Dg({.next = dg2, .cgFirst = cg1, .comment = b.Tx("first"), .recordIdSize = 1});

    b.Header({.dgFirst = dg1,
              .fhFirst = fh,
              .comment = hd_md,
              .startTimeNs = 1'700'000'000'000'000'001ULL,
              .tzOffsetMin = 60,
              .dstOffsetMin = 60,
              .timeFlags = 0x03,
              .flags = 0x02,
              .startDistance = 12.5});
    return b.Bytes();
}

class FileApiTest : public testing::Test
{
protected:
    TempFile m_file{SampleFile(), ".mf4"};
};

TEST_F(FileApiTest, FileLevelInformation)
{
    const auto f = mdf::File::Open(m_file.Path());
    EXPECT_EQ(f.Path(), m_file.Path());
    EXPECT_EQ(f.Version(), mdf::Version{410});
    EXPECT_EQ(f.Version().MajorNumber(), 4U);
    EXPECT_EQ(f.Version().MinorNumber(), 10U);
    EXPECT_EQ(f.VersionString(), "4.10");
    EXPECT_EQ(f.ProgramId(), "mdftest");
    EXPECT_TRUE(f.IsFinalized());
    EXPECT_EQ(f.UnfinalizedFlags(), 0);
}

TEST_F(FileApiTest, Header)
{
    const auto f = mdf::File::Open(m_file.Path());
    const auto h = f.Header();
    EXPECT_EQ(h.StartTime().time_since_epoch(), std::chrono::nanoseconds(1'700'000'000'000'000'001LL));
    EXPECT_TRUE(h.IsLocalTime());
    EXPECT_EQ(h.TimezoneOffset(), std::chrono::minutes(60));
    EXPECT_EQ(h.DstOffset(), std::chrono::minutes(60));
    EXPECT_FALSE(h.StartAngle().has_value());
    EXPECT_EQ(h.StartDistance(), 12.5);
    EXPECT_EQ(h.Comment(), "Road test");
    EXPECT_EQ(h.Author(), "Jane");
    EXPECT_EQ(h.Department(), "R&D");
    EXPECT_EQ(h.Project(), "P1");
    EXPECT_EQ(h.Subject(), "Car 7");
    EXPECT_EQ(h.Property("custom"), "x");
    EXPECT_FALSE(h.Property("missing").has_value());
}

TEST_F(FileApiTest, History)
{
    const auto f = mdf::File::Open(m_file.Path());
    const auto history = f.History();
    ASSERT_EQ(history.size(), 1U);
    EXPECT_EQ(history[0].Time().time_since_epoch(), std::chrono::nanoseconds(1000));
    EXPECT_FALSE(history[0].TimezoneOffset().has_value());
    EXPECT_EQ(history[0].Comment(), "init");
    EXPECT_EQ(history[0].ToolId(), "mdftest");
    EXPECT_EQ(history[0].ToolVendor(), "ACME");
    EXPECT_EQ(history[0].ToolVersion(), "2.1");
    EXPECT_EQ(history[0].UserName(), "jd");
}

TEST_F(FileApiTest, GroupsAndChannels)
{
    const auto f = mdf::File::Open(m_file.Path());
    ASSERT_EQ(f.DataGroupCount(), 2U);
    const auto groups = f.DataGroups();
    ASSERT_EQ(groups.size(), 2U);
    EXPECT_EQ(groups[0].Comment(), "first");
    EXPECT_EQ(groups[0].RecordIdSize(), 1U);
    EXPECT_FALSE(groups[0].IsSorted());
    EXPECT_TRUE(groups[1].IsSorted());
    EXPECT_EQ(groups[1].ChannelGroupCount(), 0U);

    const auto cg = groups[0].ChannelGroup(0);
    EXPECT_EQ(cg.Name(), "10ms");
    EXPECT_EQ(cg.RecordId(), 1U);
    EXPECT_EQ(cg.SampleCount(), 500U);
    EXPECT_EQ(cg.DataBytes(), 16U);
    EXPECT_EQ(cg.InvalidationBytes(), 1U);
    EXPECT_FALSE(cg.IsVariableLength());
    ASSERT_TRUE(cg.Source().has_value());
    EXPECT_EQ(cg.Source()->Name(), "ECU");
    EXPECT_EQ(groups[0].ChannelGroup(1).ChannelCount(), 0U);

    ASSERT_EQ(cg.ChannelCount(), 4U);
    const auto names = [&] {
        std::vector<std::string> n;
        for (const auto& ch : cg.Channels()) {
            n.emplace_back(ch.Name());
        }
        return n;
    }();
    EXPECT_EQ(names, (std::vector<std::string>{"time", "Speed", "Flag", "Calc"}));

    const auto master = cg.Master();
    ASSERT_TRUE(master.has_value());
    EXPECT_EQ(master->Name(), "time");
    EXPECT_TRUE(master->IsMaster());
    EXPECT_EQ(master->Type(), mdf::ChannelType::Master);
    EXPECT_EQ(master->SyncType(), mdf::SyncType::Time);
    EXPECT_EQ(master->Unit(), "s") << "falls back to the conversion unit";

    const auto speed = cg.FindChannel("Speed");
    ASSERT_TRUE(speed.has_value());
    EXPECT_EQ(speed->Unit(), "km/h");
    EXPECT_EQ(speed->Comment(), "vehicle speed");
    EXPECT_NE(speed->CommentXml().find("CNcomment"), std::string_view::npos);
    EXPECT_EQ(speed->DataType(), mdf::DataType::FloatLe);
    EXPECT_EQ(speed->ByteOffset(), 8U);
    EXPECT_EQ(speed->BitCount(), 32U);
    EXPECT_TRUE(speed->HasInvalidationBit());
    EXPECT_FALSE(speed->AllValuesInvalid());
    EXPECT_EQ(speed->Precision(), 1);
    EXPECT_FALSE(speed->ValueRange().has_value());
    EXPECT_FALSE(speed->Conversion().has_value());
    ASSERT_TRUE(speed->Source().has_value());
    EXPECT_EQ(speed->Source()->Path(), "CAN1");
    EXPECT_EQ(speed->Source()->Type(), mdf::SourceType::Ecu);
    EXPECT_EQ(speed->Source()->BusType(), mdf::BusType::Can);

    EXPECT_FALSE(cg.FindChannel("nope").has_value());
    EXPECT_EQ(f.FindChannel("Calc")->Unit(), "Nm");
    EXPECT_FALSE(f.FindChannel("nope").has_value());
}

TEST_F(FileApiTest, Conversions)
{
    const auto f = mdf::File::Open(m_file.Path());
    const auto flag = f.FindChannel("Flag")->Conversion();
    ASSERT_TRUE(flag.has_value());
    EXPECT_EQ(flag->Type(), mdf::ConversionType::ValueToText);
    EXPECT_EQ(flag->Name(), "states");
    ASSERT_EQ(flag->Values().size(), 2U);
    ASSERT_EQ(flag->ReferenceCount(), 3U);
    EXPECT_EQ(flag->ReferenceText(0), "Off");
    EXPECT_EQ(flag->ReferenceText(1), "On");
    EXPECT_FALSE(flag->ReferenceText(2).has_value());
    const auto inner = flag->ReferenceConversion(2);
    ASSERT_TRUE(inner.has_value());
    EXPECT_EQ(inner->Type(), mdf::ConversionType::Linear);
    EXPECT_FALSE(flag->ReferenceConversion(0).has_value());
    EXPECT_FALSE(flag->ReferenceText(99).has_value());
    EXPECT_FALSE(flag->Inverse().has_value());
    EXPECT_TRUE(flag->Formula().empty());

    const auto calc = f.FindChannel("Calc")->Conversion();
    EXPECT_EQ(calc->Type(), mdf::ConversionType::Algebraic);
    EXPECT_EQ(calc->Formula(), "X*2+1");
}

TEST_F(FileApiTest, OutOfRangeIndexThrows)
{
    const auto f = mdf::File::Open(m_file.Path());
    try {
        (void)f.DataGroup(2);
        FAIL();
    } catch (const mdf::Error& e) {
        EXPECT_EQ(e.code(), mdf::errc::OutOfRange);
    }
    EXPECT_THROW((void)f.DataGroup(0).ChannelGroup(5), mdf::Error);
    EXPECT_THROW((void)f.DataGroup(0).ChannelGroup(0).Channel(4), mdf::Error);
}

TEST_F(FileApiTest, HandlesSurviveMove)
{
    auto f = mdf::File::Open(m_file.Path());
    const auto ch = f.FindChannel("Speed");
    const mdf::File moved = std::move(f);
    EXPECT_EQ(ch->Name(), "Speed");
    EXPECT_EQ(moved.DataGroupCount(), 2U);
}

TEST_F(FileApiTest, AllIoModes)
{
    for (const auto mode : {mdf::IoMode::Automatic, mdf::IoMode::Buffered, mdf::IoMode::MemoryMapped}) {
        const auto f = mdf::File::Open(m_file.Path(), {.ioMode = mode});
        EXPECT_EQ(f.FindChannel("Speed")->Unit(), "km/h");
    }
}

TEST(FileApi, LoggerReceivesWarnings)
{
    Mdf4Builder b(499);
    const TempFile file(b.Bytes(), ".mf4");
    RecordingLogger log;
    const auto f = mdf::File::Open(file.Path(), {.logger = &log});
    EXPECT_EQ(f.Version().number, 499);
    EXPECT_EQ(log.Count("newer", mdf::Severity::Warning), 1U);
}

TEST(FileApi, RejectsUnsupportedFiles)
{
    const auto expect_code = [](const std::vector<std::byte>& bytes, mdf::errc code) {
        const TempFile file(bytes);
        try {
            (void)mdf::File::Open(file.Path());
            FAIL() << "expected error";
        } catch (const mdf::Error& e) {
            EXPECT_EQ(e.code(), code) << e.what();
        }
    };

    expect_code(std::vector<std::byte>(100, std::byte{'z'}), mdf::errc::NotAnMdfFile);
    expect_code({}, mdf::errc::NotAnMdfFile);
    expect_code(Mdf4Builder(213).Bytes(), mdf::errc::UnsupportedVersion);
    expect_code(Mdf4Builder(330).Bytes(), mdf::errc::InvalidLink); // MDF 4 blocks in an MDF 3 file
    expect_code(Mdf4Builder(500).Bytes(), mdf::errc::UnsupportedVersion);
}

TEST(FileApi, MissingFile)
{
    const TempFile missing;
    try {
        (void)mdf::File::Open(missing.Path());
        FAIL();
    } catch (const mdf::Error& e) {
        EXPECT_EQ(e.code(), std::errc::no_such_file_or_directory);
    }
}

TEST(FileApi, EnumNames)
{
    EXPECT_EQ(mdf::ToString(mdf::ChannelType::VirtualMaster), "virtual_master");
    EXPECT_EQ(mdf::ToString(mdf::DataType::StringUtf16Be), "string_utf16_be");
    EXPECT_EQ(mdf::ToString(static_cast<mdf::DataType>(200)), "unknown");
    EXPECT_EQ(mdf::ToString(mdf::ConversionType::BitfieldText), "bitfield_text");
    EXPECT_EQ(mdf::ToString(mdf::SyncType::Angle), "angle");
    EXPECT_EQ(mdf::ToString(mdf::SourceType::Tool), "tool");
    EXPECT_EQ(mdf::ToString(mdf::BusType::FlexRay), "flexray");
}

} // namespace
