//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <mdf/error.hpp>

#include "detail/diagnostics.hpp"
#include "detail/id_block.hpp"
#include "detail/io/file_source.hpp"
#include "detail/mdf4/block.hpp"
#include "detail/mdf4/parser.hpp"
#include "support/mdf4_builder.hpp"
#include "support/recording_logger.hpp"

#include <gtest/gtest.h>

#include <stop_token>

namespace mdf::detail {
namespace {

using test::Mdf4Builder;
using test::RecordingLogger;

model::File ParseBytes(const std::vector<std::byte>& bytes, Logger* logger = nullptr, std::stop_token stop = {})
{
    const auto source = MakeMemorySource(bytes);
    std::vector<std::byte> scratch;
    const auto id = ParseIdBlock(source->View(0, id_block_size, scratch));
    return mdf4::Parse(*source, id, Diagnostics(logger), std::move(stop));
}

void ExpectError(const std::vector<std::byte>& bytes, std::error_code code, std::optional<std::uint64_t> offset = {})
{
    try {
        (void)ParseBytes(bytes);
        FAIL() << "expected mdf::Error " << code.message();
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), code) << e.what();
        if (offset) {
            EXPECT_EQ(e.FileOffset(), offset) << e.what();
        }
    }
}

/// A small but complete file: one DG with one CG and three channels.
struct SampleFile
{
    Mdf4Builder b{420};
    std::uint64_t dg = 0, cg = 0, cnTime = 0, cnRpm = 0, cnGear = 0, ccLinear = 0, ccText = 0, si = 0;

    SampleFile()
    {
        const auto hd_md = b.Md("<HDcomment><TX>Test drive</TX><common_properties>"
                                "<e name=\"author\">Jane</e><e name=\"project\">P1</e>"
                                "</common_properties></HDcomment>");
        const auto fh_md = b.Md("<FHcomment><TX>created</TX><tool_id>mdftest</tool_id>"
                                "<tool_vendor>ACME</tool_vendor><tool_version>1.0</tool_version>"
                                "<user_name>jane</user_name></FHcomment>");
        const auto fh = b.Fh({.comment = fh_md,
                              .timeNs = 1'700'000'000'000'000'000ULL,
                              .tzOffsetMin = 60,
                              .dstOffsetMin = 0,
                              .timeFlags = 0x02});

        si = b.Si({.name = b.Tx("ECU1"), .path = b.Tx("CAN1"), .type = 1, .busType = 2, .flags = 1});

        ccLinear = b.Cc({.unit = b.Tx("s"), .type = 1, .values = {0.0, 1e-3}});
        const auto cc_nested = b.Cc({.type = 1, .values = {1.0, 2.0}});
        ccText = b.Cc({.refs = {b.Tx("N"), b.Tx("D"), cc_nested}, .type = 7, .values = {0.0, 1.0}});

        cnGear = b.Cn({.name = b.Tx("Gear"),
                       .conversion = ccText,
                       .comment = b.Md("<CNcomment><TX>gear</TX></CNcomment>"),
                       .dataType = 0,
                       .bitOffset = 4,
                       .byteOffset = 10,
                       .bitCount = 4});
        cnRpm = b.Cn({.name = b.Tx("EngineSpeed"),
                      .source = si,
                      .unit = b.Tx("rpm"),
                      .comment = b.Tx("speed"),
                      .dataType = 1,
                      .byteOffset = 8,
                      .bitCount = 16,
                      .flags = 0x02 | 0x04 | 0x08 | 0x10 | 0x20,
                      .invalBitPos = 3,
                      .precision = 2,
                      .rangeMin = 0,
                      .rangeMax = 8000,
                      .limitMin = 10,
                      .limitMax = 7000,
                      .extMin = 5,
                      .extMax = 7500});
        cnTime =
            b.Cn({.name = b.Tx("t"), .conversion = ccLinear, .type = 2, .syncType = 1, .dataType = 4, .bitCount = 64});
        b.Chain({cnTime, cnRpm, cnGear});

        cg = b.Cg({.cnFirst = cnTime,
                   .acqName = b.Tx("Fast"),
                   .acqSource = si,
                   .comment = b.Tx("cg comment"),
                   .cycleCount = 100,
                   .dataBytes = 11,
                   .invalBytes = 1});
        dg = b.Dg({.cgFirst = cg, .comment = b.Tx("dg comment")});

        b.Header({.dgFirst = dg,
                  .fhFirst = fh,
                  .comment = hd_md,
                  .startTimeNs = 1'600'000'000'123'456'789ULL,
                  .tzOffsetMin = 120,
                  .dstOffsetMin = 60,
                  .timeFlags = 0x02,
                  .timeClass = 10,
                  .flags = 0x01,
                  .startAngle = 1.5});
    }
};

TEST(Mdf4Block, ReadsHeaderLinksAndData)
{
    Mdf4Builder b;
    const std::vector<std::byte> data{std::byte{1}, std::byte{2}};
    const auto off = b.Block("XY", {0x10, 0x20}, data);
    const auto source = MakeMemorySource(b.Bytes());

    const auto block = mdf4::Block::Read(*source, off);
    EXPECT_EQ(block.Type(), "XY");
    EXPECT_EQ(block.Length(), 24U + 16U + 2U);
    ASSERT_EQ(block.LinkCount(), 2U);
    EXPECT_EQ(block.Link(1), 0x20U);
    EXPECT_EQ(block.Link(5), 0U) << "missing links read as NIL";
    ASSERT_EQ(block.Data().size(), 2U);
    EXPECT_EQ(block.DataOffset(), off + 40);
}

TEST(Mdf4Block, RejectsInvalidBlocks)
{
    Mdf4Builder b;
    const auto off = b.Block("XY", {1, 2});
    auto bytes = b.Bytes();

    const auto source = MakeMemorySource(bytes);
    EXPECT_THROW((void)mdf4::Block::Read(*source, bytes.size()), Error);
    try {
        (void)mdf4::Block::Read(*source, 8); // inside the ID block
        FAIL();
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), errc::InvalidLink);
    }

    // link_count larger than the length allows
    auto broken = bytes;
    StoreLe<std::uint64_t>(broken.data() + off + 16, 100);
    try {
        (void)mdf4::Block::Read(*MakeMemorySource(broken), off);
        FAIL();
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), errc::FormatError);
        EXPECT_EQ(e.FileOffset(), off);
    }

    // length beyond end of file
    broken = bytes;
    StoreLe<std::uint64_t>(broken.data() + off + 8, 4096);
    try {
        (void)mdf4::Block::Read(*MakeMemorySource(broken), off);
        FAIL();
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), errc::TruncatedFile);
    }
}

TEST(Mdf4Parser, MinimalFile)
{
    Mdf4Builder b(410);
    RecordingLogger log;
    const auto file = ParseBytes(b.Bytes(), &log);
    EXPECT_EQ(file.version.number, 410);
    EXPECT_EQ(file.versionString, "4.10");
    EXPECT_EQ(file.programId, "mdftest");
    EXPECT_TRUE(file.finalized);
    EXPECT_TRUE(file.dataGroups.empty());
    EXPECT_TRUE(file.history.empty());
    EXPECT_EQ(log.CountAtLeast(Severity::Warning), 0U);
}

TEST(Mdf4Parser, CompleteStructure)
{
    const SampleFile s;
    RecordingLogger log;
    const auto file = ParseBytes(s.b.Bytes(), &log);
    EXPECT_EQ(log.CountAtLeast(Severity::Warning), 0U);

    // header
    const auto& h = file.header;
    EXPECT_EQ(h.startTimeNs, 1'600'000'000'123'456'789LL);
    EXPECT_EQ(h.tzOffsetMin, 120);
    EXPECT_EQ(h.dstOffsetMin, 60);
    EXPECT_FALSE(h.localTime);
    EXPECT_EQ(h.timeClass, 10);
    EXPECT_EQ(h.startAngleRad, 1.5);
    EXPECT_FALSE(h.startDistanceM.has_value());
    EXPECT_EQ(h.comment.text, "Test drive");
    EXPECT_NE(h.comment.xml.find("<HDcomment>"), std::string::npos);
    ASSERT_EQ(h.properties.size(), 2U);
    EXPECT_EQ(h.properties[0].first, "author");
    EXPECT_EQ(h.properties[0].second, "Jane");

    // history
    ASSERT_EQ(file.history.size(), 1U);
    EXPECT_EQ(file.history[0].toolId, "mdftest");
    EXPECT_EQ(file.history[0].toolVendor, "ACME");
    EXPECT_EQ(file.history[0].userName, "jane");
    EXPECT_EQ(file.history[0].tzOffsetMin, 60);
    EXPECT_EQ(file.history[0].comment.text, "created");

    // structure
    ASSERT_EQ(file.dataGroups.size(), 1U);
    const auto& dg = file.dataGroups[0];
    EXPECT_EQ(dg.comment.text, "dg comment");
    EXPECT_EQ(dg.fileOffset, s.dg);
    ASSERT_EQ(dg.channelGroups.size(), 1U);
    const auto& cg = dg.channelGroups[0];
    EXPECT_EQ(cg.acquisitionName, "Fast");
    EXPECT_EQ(cg.cycleCount, 100U);
    EXPECT_EQ(cg.dataBytes, 11U);
    EXPECT_EQ(cg.invalidationBytes, 1U);
    ASSERT_EQ(cg.channels.size(), 3U);
    EXPECT_EQ(cg.master, 0U);

    const auto& t = cg.channels[0];
    EXPECT_EQ(t.name, "t");
    EXPECT_EQ(t.type, ChannelType::Master);
    EXPECT_EQ(t.syncType, SyncType::Time);
    EXPECT_EQ(t.dataType, DataType::FloatLe);
    EXPECT_EQ(t.bitCount, 64U);
    EXPECT_FALSE(t.hasUnit);
    ASSERT_NE(t.conversion, model::no_index);
    const auto& lin = file.conversions[t.conversion];
    EXPECT_EQ(lin.type, ConversionType::Linear);
    EXPECT_EQ(lin.unit.text, "s");
    EXPECT_EQ(lin.values, (std::vector<double>{0.0, 1e-3}));

    const auto& rpm = cg.channels[1];
    EXPECT_EQ(rpm.name, "EngineSpeed");
    EXPECT_TRUE(rpm.hasUnit);
    EXPECT_EQ(rpm.unit.text, "rpm");
    EXPECT_EQ(rpm.comment.text, "speed");
    EXPECT_EQ(rpm.dataType, DataType::UnsignedBe);
    EXPECT_EQ(rpm.byteOffset, 8U);
    EXPECT_EQ(rpm.bitCount, 16U);
    EXPECT_EQ(rpm.invalidationBitPos, 3U);
    EXPECT_EQ(rpm.precision, 2);
    EXPECT_EQ(rpm.valueRange, std::make_pair(0.0, 8000.0));
    EXPECT_EQ(rpm.limit, std::make_pair(10.0, 7000.0));
    EXPECT_EQ(rpm.limitExtended, std::make_pair(5.0, 7500.0));
    ASSERT_NE(rpm.source, model::no_index);
    const auto& si = file.sources[rpm.source];
    EXPECT_EQ(si.name, "ECU1");
    EXPECT_EQ(si.path, "CAN1");
    EXPECT_EQ(si.type, SourceType::Ecu);
    EXPECT_EQ(si.busType, BusType::Can);
    EXPECT_TRUE(si.simulated);
    EXPECT_EQ(cg.source, rpm.source) << "shared SI block parsed once";

    const auto& gear = cg.channels[2];
    EXPECT_EQ(gear.bitOffset, 4U);
    EXPECT_EQ(gear.comment.text, "gear");
    EXPECT_FALSE(gear.precision.has_value());
    const auto& text = file.conversions[gear.conversion];
    EXPECT_EQ(text.type, ConversionType::ValueToText);
    ASSERT_EQ(text.refs.size(), 3U);
    EXPECT_EQ(std::get<std::string>(text.refs[0]), "N");
    EXPECT_EQ(std::get<std::string>(text.refs[1]), "D");
    const auto nested = std::get<model::Index>(text.refs[2]);
    EXPECT_EQ(file.conversions[nested].values, (std::vector<double>{1.0, 2.0}));
    EXPECT_EQ(file.conversions.size(), 3U);
}

TEST(Mdf4Parser, SharedConversionIsParsedOnce)
{
    Mdf4Builder b;
    const auto cc = b.Cc({.type = 1, .values = {0, 2}});
    const auto cn2 = b.Cn({.name = b.Tx("b"), .conversion = cc});
    const auto cn1 = b.Cn({.next = cn2, .name = b.Tx("a"), .conversion = cc});
    const auto cg = b.Cg({.cnFirst = cn1});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg})});

    const auto file = ParseBytes(b.Bytes());
    ASSERT_EQ(file.conversions.size(), 1U);
    const auto& chs = file.dataGroups[0].channelGroups[0].channels;
    EXPECT_EQ(chs[0].conversion, 0U);
    EXPECT_EQ(chs[1].conversion, 0U);
}

TEST(Mdf4Parser, MasterPrefersTimeSync)
{
    Mdf4Builder b;
    const auto angle = b.Cn({.name = b.Tx("angle"), .type = 2, .syncType = 2});
    const auto time = b.Cn({.name = b.Tx("time"), .type = 3, .syncType = 1, .bitCount = 0});
    const auto sig = b.Cn({.name = b.Tx("x")});
    b.Chain({sig, angle, time});
    b.Header({.dgFirst = b.Dg({.cgFirst = b.Cg({.cnFirst = sig})})});

    const auto file = ParseBytes(b.Bytes());
    EXPECT_EQ(file.dataGroups[0].channelGroups[0].master, 2U);
}

TEST(Mdf4Parser, UnsortedDataGroupWithVlsdGroup)
{
    Mdf4Builder b;
    const auto vlsd = b.Cg({.recordId = 2, .flags = 0x01, .dataBytes = 0x10, .invalBytes = 0x1});
    const auto cg = b.Cg({.next = vlsd, .cnFirst = b.Cn({.name = b.Tx("s"), .type = 1}), .recordId = 1});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg, .recordIdSize = 1})});

    const auto file = ParseBytes(b.Bytes());
    const auto& dg = file.dataGroups[0];
    EXPECT_EQ(dg.recordIdSize, 1U);
    ASSERT_EQ(dg.channelGroups.size(), 2U);
    EXPECT_TRUE(dg.channelGroups[1].IsVlsd());
    EXPECT_EQ(dg.channelGroups[1].VlDataLength(), 0x1'0000'0010ULL);
    EXPECT_TRUE(dg.channelGroups[1].channels.empty());
}

// --- robustness: tolerated content ---------------------------------------------

TEST(Mdf4Parser, FutureVersionAndExtraContentAreTolerated)
{
    Mdf4Builder b(450);
    auto f = Mdf4Builder::CnFields{.name = b.Tx("x"), .extraLinks = {0, 0}, .extraData = 16};
    const auto cn = b.Cn(f);
    const auto unknown = b.Block("ZZ", {}, {});
    const auto cg = b.Cg({.cnFirst = cn, .comment = unknown});
    b.Header({.dgFirst = b.Dg({.cgFirst = cg}), .atFirst = 64});

    RecordingLogger log;
    const auto file = ParseBytes(b.Bytes(), &log);
    EXPECT_EQ(file.version.number, 450);
    ASSERT_EQ(file.dataGroups[0].channelGroups[0].channels.size(), 1U);
    EXPECT_EQ(file.dataGroups[0].channelGroups[0].channels[0].name, "x");
    EXPECT_EQ(log.Count("newer than", Severity::Warning), 1U);
    EXPECT_EQ(log.Count("extra links", Severity::Warning), 1U);
    EXPECT_EQ(log.Count("##ZZ", Severity::Warning), 1U);
    EXPECT_EQ(log.Count("attachments", Severity::Info), 1U);
}

TEST(Mdf4Parser, UnsupportedFeaturesReportedOnce)
{
    Mdf4Builder b;
    const auto list = b.Block("CL", {0, 0}, std::vector<std::byte>(16));
    const auto cn2 = b.Cn({.composition = list, .name = b.Tx("s2")});
    const auto cn1 = b.Cn({.next = cn2, .composition = list, .name = b.Tx("s1")});
    b.Header({.dgFirst = b.Dg({.cgFirst = b.Cg({.cnFirst = cn1})})});

    RecordingLogger log;
    const auto file = ParseBytes(b.Bytes(), &log);
    EXPECT_EQ(file.dataGroups[0].channelGroups[0].channels.size(), 2U);
    EXPECT_EQ(log.Count("CL/CV/CU/DS", Severity::Info), 1U);
    EXPECT_EQ(log.Count("not supported yet", Severity::Info), 1U);
}

TEST(Mdf4Parser, BrokenOptionalBlocksAreIgnored)
{
    Mdf4Builder b;
    const std::uint64_t beyond_eof = 1'000'000;
    const auto bad_xml = b.Md("<CNcomment><TX>unclosed</CNcomment>");
    const auto cn = b.Cn({.name = b.Tx("x"),
                          .source = beyond_eof,
                          .conversion = 72 /* inside HD */,
                          .unit = beyond_eof,
                          .comment = bad_xml});
    b.Header({.dgFirst = b.Dg({.cgFirst = b.Cg({.cnFirst = cn})})});

    RecordingLogger log;
    const auto file = ParseBytes(b.Bytes(), &log);
    const auto& ch = file.dataGroups[0].channelGroups[0].channels[0];
    EXPECT_EQ(ch.name, "x");
    EXPECT_EQ(ch.source, model::no_index);
    EXPECT_EQ(ch.conversion, model::no_index);
    EXPECT_FALSE(ch.hasUnit);
    EXPECT_TRUE(ch.comment.text.empty());
    EXPECT_FALSE(ch.comment.xml.empty()) << "raw XML kept";
    EXPECT_EQ(log.CountAtLeast(Severity::Warning), 4U);
}

TEST(Mdf4Parser, CyclicConversionReferencesTerminate)
{
    Mdf4Builder b;
    const auto cc1 = b.Cc({.refs = {0}, .type = 7, .values = {1}});
    const auto cc2 = b.Cc({.inverse = cc1, .refs = {cc1}, .type = 7, .values = {1}});
    b.SetLink(cc1, 4, cc2); // cc1.ref[0] -> cc2 -> cc1
    b.SetLink(cc1, 3, cc2); // cc1.inverse -> cc2
    const auto cn = b.Cn({.name = b.Tx("x"), .conversion = cc1});
    b.Header({.dgFirst = b.Dg({.cgFirst = b.Cg({.cnFirst = cn})})});

    RecordingLogger log;
    const auto file = ParseBytes(b.Bytes(), &log);
    EXPECT_NE(file.dataGroups[0].channelGroups[0].channels[0].conversion, model::no_index);
    EXPECT_GE(log.Count("cyclic"), 1U);
}

TEST(Mdf4Parser, UnfinalizedFileIsReported)
{
    Mdf4Builder b(420, "UnFinMF ");
    StoreLe<std::uint16_t>(b.Raw().data() + 60, 0x0005);
    RecordingLogger log;
    const auto file = ParseBytes(b.Bytes(), &log);
    EXPECT_FALSE(file.finalized);
    EXPECT_EQ(file.unfinalizedFlags, 0x0005);
    EXPECT_EQ(log.Count("not finalized", Severity::Warning), 1U);
}

// --- robustness: fatal structure errors -----------------------------------------

TEST(Mdf4Parser, DataGroupLinkBeyondEndOfFile)
{
    Mdf4Builder b;
    b.Header({.dgFirst = 1'000'000});
    ExpectError(b.Bytes(), errc::InvalidLink, 1'000'000);
}

TEST(Mdf4Parser, ChannelLinkToWrongBlockType)
{
    Mdf4Builder b;
    const auto si = b.Si({});
    b.Header({.dgFirst = b.Dg({.cgFirst = b.Cg({.cnFirst = si})})});
    ExpectError(b.Bytes(), errc::InvalidLink, si);
}

TEST(Mdf4Parser, ChannelCycle)
{
    Mdf4Builder b;
    const auto cn1 = b.Cn({.name = b.Tx("a")});
    const auto cn2 = b.Cn({.next = cn1, .name = b.Tx("b")});
    b.SetLink(cn1, 0, cn2);
    b.Header({.dgFirst = b.Dg({.cgFirst = b.Cg({.cnFirst = cn1})})});
    ExpectError(b.Bytes(), errc::FormatError, cn1);
}

TEST(Mdf4Parser, DataGroupCycle)
{
    Mdf4Builder b;
    const auto dg = b.Dg({});
    b.SetLink(dg, 0, dg);
    b.Header({.dgFirst = dg});
    ExpectError(b.Bytes(), errc::FormatError, dg);
}

TEST(Mdf4Parser, TooFewLinksInChannel)
{
    Mdf4Builder b;
    const std::vector<std::byte> data(72);
    const auto cn = b.Block("CN", {0, 0, 0}, data);
    b.Header({.dgFirst = b.Dg({.cgFirst = b.Cg({.cnFirst = cn})})});
    ExpectError(b.Bytes(), errc::FormatError, cn);
}

TEST(Mdf4Parser, TruncatedChannelData)
{
    Mdf4Builder b;
    const std::vector<std::byte> data(40);
    const auto cn = b.Block("CN", {0, 0, 0, 0, 0, 0, 0, 0}, data);
    b.Header({.dgFirst = b.Dg({.cgFirst = b.Cg({.cnFirst = cn})})});
    ExpectError(b.Bytes(), errc::FormatError, cn);
}

TEST(Mdf4Parser, MissingHeaderBlock)
{
    Mdf4Builder b;
    auto bytes = b.Bytes();
    bytes.resize(64 + 10);
    ExpectError(bytes, errc::InvalidLink, 64);

    bytes = b.Bytes();
    bytes[66] = std::byte{'X'}; // "##XD"
    ExpectError(bytes, errc::InvalidLink, 64);
}

TEST(Mdf4Parser, CancellationStopsParsing)
{
    const SampleFile s;
    std::stop_source stop;
    stop.request_stop();
    EXPECT_THROW((void)ParseBytes(s.b.Bytes(), nullptr, stop.get_token()), OperationCancelled);
}

TEST(IdBlock, RejectsNonMdfData)
{
    std::vector<std::byte> junk(64, std::byte{'x'});
    try {
        (void)ParseIdBlock(junk);
        FAIL();
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), errc::NotAnMdfFile);
    }
    EXPECT_THROW((void)ParseIdBlock(std::span(junk).first(10)), Error);
}

TEST(IdBlock, ParsesFields)
{
    const Mdf4Builder b(430);
    const auto id = ParseIdBlock(b.Bytes());
    EXPECT_EQ(id.version, 430);
    EXPECT_EQ(id.versionString, "4.30");
    EXPECT_EQ(id.programId, "mdftest");
    EXPECT_TRUE(id.IsFinalized());
}

} // namespace
} // namespace mdf::detail
