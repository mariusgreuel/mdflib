#include "detail/diagnostics.hpp"
#include "detail/id_block.hpp"
#include "detail/io/file_source.hpp"
#include "detail/mdf4/block.hpp"
#include "detail/mdf4/parser.hpp"

#include "support/mdf4_builder.hpp"
#include "support/recording_logger.hpp"

#include <mdf/error.hpp>

#include <gtest/gtest.h>

#include <stop_token>

namespace mdf::detail {
namespace {

using test::Mdf4Builder;
using test::RecordingLogger;

model::File parse_bytes(const std::vector<std::byte>& bytes, Logger* logger = nullptr, std::stop_token stop = {})
{
    const auto source = make_memory_source(bytes);
    std::vector<std::byte> scratch;
    const auto id = parse_id_block(source->view(0, id_block_size, scratch));
    return mdf4::parse(*source, id, Diagnostics(logger), std::move(stop));
}

void expect_error(const std::vector<std::byte>& bytes, std::error_code code, std::optional<std::uint64_t> offset = {})
{
    try {
        (void)parse_bytes(bytes);
        FAIL() << "expected mdf::Error " << code.message();
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), code) << e.what();
        if (offset) {
            EXPECT_EQ(e.file_offset(), offset) << e.what();
        }
    }
}

/// A small but complete file: one DG with one CG and three channels.
struct SampleFile
{
    Mdf4Builder b{420};
    std::uint64_t dg = 0, cg = 0, cn_time = 0, cn_rpm = 0, cn_gear = 0, cc_linear = 0, cc_text = 0, si = 0;

    SampleFile()
    {
        const auto hd_md = b.md("<HDcomment><TX>Test drive</TX><common_properties>"
                                "<e name=\"author\">Jane</e><e name=\"project\">P1</e>"
                                "</common_properties></HDcomment>");
        const auto fh_md = b.md("<FHcomment><TX>created</TX><tool_id>mdftest</tool_id>"
                                "<tool_vendor>ACME</tool_vendor><tool_version>1.0</tool_version>"
                                "<user_name>jane</user_name></FHcomment>");
        const auto fh = b.fh({.comment = fh_md, .time_ns = 1'700'000'000'000'000'000ULL, .tz_offset_min = 60,
                              .dst_offset_min = 0, .time_flags = 0x02});

        si = b.si({.name = b.tx("ECU1"), .path = b.tx("CAN1"), .type = 1, .bus_type = 2, .flags = 1});

        cc_linear = b.cc({.unit = b.tx("s"), .type = 1, .values = {0.0, 1e-3}});
        const auto cc_nested = b.cc({.type = 1, .values = {1.0, 2.0}});
        cc_text = b.cc({.refs = {b.tx("N"), b.tx("D"), cc_nested}, .type = 7, .values = {0.0, 1.0}});

        cn_gear = b.cn({.name = b.tx("Gear"), .conversion = cc_text, .comment = b.md("<CNcomment><TX>gear</TX></CNcomment>"),
                        .data_type = 0, .bit_offset = 4, .byte_offset = 10, .bit_count = 4});
        cn_rpm = b.cn({.name = b.tx("EngineSpeed"), .source = si, .unit = b.tx("rpm"), .comment = b.tx("speed"),
                       .data_type = 1, .byte_offset = 8, .bit_count = 16, .flags = 0x02 | 0x04 | 0x08 | 0x10 | 0x20,
                       .inval_bit_pos = 3, .precision = 2, .range_min = 0, .range_max = 8000, .limit_min = 10,
                       .limit_max = 7000, .ext_min = 5, .ext_max = 7500});
        cn_time = b.cn({.name = b.tx("t"), .conversion = cc_linear, .type = 2, .sync_type = 1, .data_type = 4,
                        .bit_count = 64});
        b.chain({cn_time, cn_rpm, cn_gear});

        cg = b.cg({.cn_first = cn_time, .acq_name = b.tx("Fast"), .acq_source = si, .comment = b.tx("cg comment"),
                   .cycle_count = 100, .data_bytes = 11, .inval_bytes = 1});
        dg = b.dg({.cg_first = cg, .comment = b.tx("dg comment")});

        b.header({.dg_first = dg, .fh_first = fh, .comment = hd_md, .start_time_ns = 1'600'000'000'123'456'789ULL,
                  .tz_offset_min = 120, .dst_offset_min = 60, .time_flags = 0x02, .time_class = 10, .flags = 0x01,
                  .start_angle = 1.5});
    }
};

TEST(Mdf4Block, ReadsHeaderLinksAndData)
{
    Mdf4Builder b;
    const std::vector<std::byte> data{std::byte{1}, std::byte{2}};
    const auto off = b.block("XY", {0x10, 0x20}, data);
    const auto source = make_memory_source(b.bytes());

    const auto block = mdf4::Block::read(*source, off);
    EXPECT_EQ(block.type(), "XY");
    EXPECT_EQ(block.length(), 24U + 16U + 2U);
    ASSERT_EQ(block.link_count(), 2U);
    EXPECT_EQ(block.link(1), 0x20U);
    EXPECT_EQ(block.link(5), 0U) << "missing links read as NIL";
    ASSERT_EQ(block.data().size(), 2U);
    EXPECT_EQ(block.data_offset(), off + 40);
}

TEST(Mdf4Block, RejectsInvalidBlocks)
{
    Mdf4Builder b;
    const auto off = b.block("XY", {1, 2});
    auto bytes = b.bytes();

    const auto source = make_memory_source(bytes);
    EXPECT_THROW((void)mdf4::Block::read(*source, bytes.size()), Error);
    try {
        (void)mdf4::Block::read(*source, 8); // inside the ID block
        FAIL();
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), errc::invalid_link);
    }

    // link_count larger than the length allows
    auto broken = bytes;
    store_le<std::uint64_t>(broken.data() + off + 16, 100);
    try {
        (void)mdf4::Block::read(*make_memory_source(broken), off);
        FAIL();
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), errc::format_error);
        EXPECT_EQ(e.file_offset(), off);
    }

    // length beyond end of file
    broken = bytes;
    store_le<std::uint64_t>(broken.data() + off + 8, 4096);
    try {
        (void)mdf4::Block::read(*make_memory_source(broken), off);
        FAIL();
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), errc::truncated_file);
    }
}

TEST(Mdf4Parser, MinimalFile)
{
    Mdf4Builder b(410);
    RecordingLogger log;
    const auto file = parse_bytes(b.bytes(), &log);
    EXPECT_EQ(file.version.number, 410);
    EXPECT_EQ(file.version_string, "4.10");
    EXPECT_EQ(file.program_id, "mdftest");
    EXPECT_TRUE(file.finalized);
    EXPECT_TRUE(file.data_groups.empty());
    EXPECT_TRUE(file.history.empty());
    EXPECT_EQ(log.count_at_least(Severity::warning), 0U);
}

TEST(Mdf4Parser, CompleteStructure)
{
    const SampleFile s;
    RecordingLogger log;
    const auto file = parse_bytes(s.b.bytes(), &log);
    EXPECT_EQ(log.count_at_least(Severity::warning), 0U);

    // header
    const auto& h = file.header;
    EXPECT_EQ(h.start_time_ns, 1'600'000'000'123'456'789LL);
    EXPECT_EQ(h.tz_offset_min, 120);
    EXPECT_EQ(h.dst_offset_min, 60);
    EXPECT_FALSE(h.local_time);
    EXPECT_EQ(h.time_class, 10);
    EXPECT_EQ(h.start_angle_rad, 1.5);
    EXPECT_FALSE(h.start_distance_m.has_value());
    EXPECT_EQ(h.comment.text, "Test drive");
    EXPECT_NE(h.comment.xml.find("<HDcomment>"), std::string::npos);
    ASSERT_EQ(h.properties.size(), 2U);
    EXPECT_EQ(h.properties[0].first, "author");
    EXPECT_EQ(h.properties[0].second, "Jane");

    // history
    ASSERT_EQ(file.history.size(), 1U);
    EXPECT_EQ(file.history[0].tool_id, "mdftest");
    EXPECT_EQ(file.history[0].tool_vendor, "ACME");
    EXPECT_EQ(file.history[0].user_name, "jane");
    EXPECT_EQ(file.history[0].tz_offset_min, 60);
    EXPECT_EQ(file.history[0].comment.text, "created");

    // structure
    ASSERT_EQ(file.data_groups.size(), 1U);
    const auto& dg = file.data_groups[0];
    EXPECT_EQ(dg.comment.text, "dg comment");
    EXPECT_EQ(dg.file_offset, s.dg);
    ASSERT_EQ(dg.channel_groups.size(), 1U);
    const auto& cg = dg.channel_groups[0];
    EXPECT_EQ(cg.acquisition_name, "Fast");
    EXPECT_EQ(cg.cycle_count, 100U);
    EXPECT_EQ(cg.data_bytes, 11U);
    EXPECT_EQ(cg.invalidation_bytes, 1U);
    ASSERT_EQ(cg.channels.size(), 3U);
    EXPECT_EQ(cg.master, 0U);

    const auto& t = cg.channels[0];
    EXPECT_EQ(t.name, "t");
    EXPECT_EQ(t.type, ChannelType::master);
    EXPECT_EQ(t.sync_type, SyncType::time);
    EXPECT_EQ(t.data_type, DataType::float_le);
    EXPECT_EQ(t.bit_count, 64U);
    EXPECT_FALSE(t.has_unit);
    ASSERT_NE(t.conversion, model::no_index);
    const auto& lin = file.conversions[t.conversion];
    EXPECT_EQ(lin.type, ConversionType::linear);
    EXPECT_EQ(lin.unit.text, "s");
    EXPECT_EQ(lin.values, (std::vector<double>{0.0, 1e-3}));

    const auto& rpm = cg.channels[1];
    EXPECT_EQ(rpm.name, "EngineSpeed");
    EXPECT_TRUE(rpm.has_unit);
    EXPECT_EQ(rpm.unit.text, "rpm");
    EXPECT_EQ(rpm.comment.text, "speed");
    EXPECT_EQ(rpm.data_type, DataType::unsigned_be);
    EXPECT_EQ(rpm.byte_offset, 8U);
    EXPECT_EQ(rpm.bit_count, 16U);
    EXPECT_EQ(rpm.invalidation_bit_pos, 3U);
    EXPECT_EQ(rpm.precision, 2);
    EXPECT_EQ(rpm.value_range, std::make_pair(0.0, 8000.0));
    EXPECT_EQ(rpm.limit, std::make_pair(10.0, 7000.0));
    EXPECT_EQ(rpm.limit_extended, std::make_pair(5.0, 7500.0));
    ASSERT_NE(rpm.source, model::no_index);
    const auto& si = file.sources[rpm.source];
    EXPECT_EQ(si.name, "ECU1");
    EXPECT_EQ(si.path, "CAN1");
    EXPECT_EQ(si.type, SourceType::ecu);
    EXPECT_EQ(si.bus_type, BusType::can);
    EXPECT_TRUE(si.simulated);
    EXPECT_EQ(cg.source, rpm.source) << "shared SI block parsed once";

    const auto& gear = cg.channels[2];
    EXPECT_EQ(gear.bit_offset, 4U);
    EXPECT_EQ(gear.comment.text, "gear");
    EXPECT_FALSE(gear.precision.has_value());
    const auto& text = file.conversions[gear.conversion];
    EXPECT_EQ(text.type, ConversionType::value_to_text);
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
    const auto cc = b.cc({.type = 1, .values = {0, 2}});
    const auto cn2 = b.cn({.name = b.tx("b"), .conversion = cc});
    const auto cn1 = b.cn({.next = cn2, .name = b.tx("a"), .conversion = cc});
    const auto cg = b.cg({.cn_first = cn1});
    b.header({.dg_first = b.dg({.cg_first = cg})});

    const auto file = parse_bytes(b.bytes());
    ASSERT_EQ(file.conversions.size(), 1U);
    const auto& chs = file.data_groups[0].channel_groups[0].channels;
    EXPECT_EQ(chs[0].conversion, 0U);
    EXPECT_EQ(chs[1].conversion, 0U);
}

TEST(Mdf4Parser, MasterPrefersTimeSync)
{
    Mdf4Builder b;
    const auto angle = b.cn({.name = b.tx("angle"), .type = 2, .sync_type = 2});
    const auto time = b.cn({.name = b.tx("time"), .type = 3, .sync_type = 1, .bit_count = 0});
    const auto sig = b.cn({.name = b.tx("x")});
    b.chain({sig, angle, time});
    b.header({.dg_first = b.dg({.cg_first = b.cg({.cn_first = sig})})});

    const auto file = parse_bytes(b.bytes());
    EXPECT_EQ(file.data_groups[0].channel_groups[0].master, 2U);
}

TEST(Mdf4Parser, UnsortedDataGroupWithVlsdGroup)
{
    Mdf4Builder b;
    const auto vlsd = b.cg({.record_id = 2, .flags = 0x01, .data_bytes = 0x10, .inval_bytes = 0x1});
    const auto cg = b.cg({.next = vlsd, .cn_first = b.cn({.name = b.tx("s"), .type = 1}), .record_id = 1});
    b.header({.dg_first = b.dg({.cg_first = cg, .record_id_size = 1})});

    const auto file = parse_bytes(b.bytes());
    const auto& dg = file.data_groups[0];
    EXPECT_EQ(dg.record_id_size, 1U);
    ASSERT_EQ(dg.channel_groups.size(), 2U);
    EXPECT_TRUE(dg.channel_groups[1].is_vlsd());
    EXPECT_EQ(dg.channel_groups[1].vl_data_length(), 0x1'0000'0010ULL);
    EXPECT_TRUE(dg.channel_groups[1].channels.empty());
}

// --- robustness: tolerated content ---------------------------------------------

TEST(Mdf4Parser, FutureVersionAndExtraContentAreTolerated)
{
    Mdf4Builder b(450);
    auto f = Mdf4Builder::CnFields{.name = b.tx("x"), .extra_links = {0, 0}, .extra_data = 16};
    const auto cn = b.cn(f);
    const auto unknown = b.block("ZZ", {}, {});
    const auto cg = b.cg({.cn_first = cn, .comment = unknown});
    b.header({.dg_first = b.dg({.cg_first = cg}), .at_first = 64});

    RecordingLogger log;
    const auto file = parse_bytes(b.bytes(), &log);
    EXPECT_EQ(file.version.number, 450);
    ASSERT_EQ(file.data_groups[0].channel_groups[0].channels.size(), 1U);
    EXPECT_EQ(file.data_groups[0].channel_groups[0].channels[0].name, "x");
    EXPECT_EQ(log.count("newer than", Severity::warning), 1U);
    EXPECT_EQ(log.count("extra links", Severity::warning), 1U);
    EXPECT_EQ(log.count("##ZZ", Severity::warning), 1U);
    EXPECT_EQ(log.count("attachments", Severity::info), 1U);
}

TEST(Mdf4Parser, UnsupportedFeaturesReportedOnce)
{
    Mdf4Builder b;
    const auto child = b.cn({.name = b.tx("member")});
    const auto cn2 = b.cn({.composition = child, .name = b.tx("s2")});
    const auto cn1 = b.cn({.next = cn2, .composition = child, .name = b.tx("s1")});
    b.header({.dg_first = b.dg({.cg_first = b.cg({.cn_first = cn1})})});

    RecordingLogger log;
    const auto file = parse_bytes(b.bytes(), &log);
    EXPECT_EQ(file.data_groups[0].channel_groups[0].channels.size(), 2U) << "components are not listed";
    EXPECT_EQ(log.count("compositions"), 1U);
}

TEST(Mdf4Parser, BrokenOptionalBlocksAreIgnored)
{
    Mdf4Builder b;
    const std::uint64_t beyond_eof = 1'000'000;
    const auto bad_xml = b.md("<CNcomment><TX>unclosed</CNcomment>");
    const auto cn = b.cn({.name = b.tx("x"), .source = beyond_eof, .conversion = 72 /* inside HD */,
                          .unit = beyond_eof, .comment = bad_xml});
    b.header({.dg_first = b.dg({.cg_first = b.cg({.cn_first = cn})})});

    RecordingLogger log;
    const auto file = parse_bytes(b.bytes(), &log);
    const auto& ch = file.data_groups[0].channel_groups[0].channels[0];
    EXPECT_EQ(ch.name, "x");
    EXPECT_EQ(ch.source, model::no_index);
    EXPECT_EQ(ch.conversion, model::no_index);
    EXPECT_FALSE(ch.has_unit);
    EXPECT_TRUE(ch.comment.text.empty());
    EXPECT_FALSE(ch.comment.xml.empty()) << "raw XML kept";
    EXPECT_EQ(log.count_at_least(Severity::warning), 4U);
}

TEST(Mdf4Parser, CyclicConversionReferencesTerminate)
{
    Mdf4Builder b;
    const auto cc1 = b.cc({.refs = {0}, .type = 7, .values = {1}});
    const auto cc2 = b.cc({.inverse = cc1, .refs = {cc1}, .type = 7, .values = {1}});
    b.set_link(cc1, 4, cc2); // cc1.ref[0] -> cc2 -> cc1
    b.set_link(cc1, 3, cc2); // cc1.inverse -> cc2
    const auto cn = b.cn({.name = b.tx("x"), .conversion = cc1});
    b.header({.dg_first = b.dg({.cg_first = b.cg({.cn_first = cn})})});

    RecordingLogger log;
    const auto file = parse_bytes(b.bytes(), &log);
    EXPECT_NE(file.data_groups[0].channel_groups[0].channels[0].conversion, model::no_index);
    EXPECT_GE(log.count("cyclic"), 1U);
}

TEST(Mdf4Parser, UnfinalizedFileIsReported)
{
    Mdf4Builder b(420, "UnFinMF ");
    store_le<std::uint16_t>(b.raw().data() + 60, 0x0005);
    RecordingLogger log;
    const auto file = parse_bytes(b.bytes(), &log);
    EXPECT_FALSE(file.finalized);
    EXPECT_EQ(file.unfinalized_flags, 0x0005);
    EXPECT_EQ(log.count("not finalized", Severity::warning), 1U);
}

// --- robustness: fatal structure errors -----------------------------------------

TEST(Mdf4Parser, DataGroupLinkBeyondEndOfFile)
{
    Mdf4Builder b;
    b.header({.dg_first = 1'000'000});
    expect_error(b.bytes(), errc::invalid_link, 1'000'000);
}

TEST(Mdf4Parser, ChannelLinkToWrongBlockType)
{
    Mdf4Builder b;
    const auto si = b.si({});
    b.header({.dg_first = b.dg({.cg_first = b.cg({.cn_first = si})})});
    expect_error(b.bytes(), errc::invalid_link, si);
}

TEST(Mdf4Parser, ChannelCycle)
{
    Mdf4Builder b;
    const auto cn1 = b.cn({.name = b.tx("a")});
    const auto cn2 = b.cn({.next = cn1, .name = b.tx("b")});
    b.set_link(cn1, 0, cn2);
    b.header({.dg_first = b.dg({.cg_first = b.cg({.cn_first = cn1})})});
    expect_error(b.bytes(), errc::format_error, cn1);
}

TEST(Mdf4Parser, DataGroupCycle)
{
    Mdf4Builder b;
    const auto dg = b.dg({});
    b.set_link(dg, 0, dg);
    b.header({.dg_first = dg});
    expect_error(b.bytes(), errc::format_error, dg);
}

TEST(Mdf4Parser, TooFewLinksInChannel)
{
    Mdf4Builder b;
    const std::vector<std::byte> data(72);
    const auto cn = b.block("CN", {0, 0, 0}, data);
    b.header({.dg_first = b.dg({.cg_first = b.cg({.cn_first = cn})})});
    expect_error(b.bytes(), errc::format_error, cn);
}

TEST(Mdf4Parser, TruncatedChannelData)
{
    Mdf4Builder b;
    const std::vector<std::byte> data(40);
    const auto cn = b.block("CN", {0, 0, 0, 0, 0, 0, 0, 0}, data);
    b.header({.dg_first = b.dg({.cg_first = b.cg({.cn_first = cn})})});
    expect_error(b.bytes(), errc::format_error, cn);
}

TEST(Mdf4Parser, MissingHeaderBlock)
{
    Mdf4Builder b;
    auto bytes = b.bytes();
    bytes.resize(64 + 10);
    expect_error(bytes, errc::invalid_link, 64);

    bytes = b.bytes();
    bytes[66] = std::byte{'X'}; // "##XD"
    expect_error(bytes, errc::invalid_link, 64);
}

TEST(Mdf4Parser, CancellationStopsParsing)
{
    const SampleFile s;
    std::stop_source stop;
    stop.request_stop();
    EXPECT_THROW((void)parse_bytes(s.b.bytes(), nullptr, stop.get_token()), OperationCancelled);
}

TEST(IdBlock, RejectsNonMdfData)
{
    std::vector<std::byte> junk(64, std::byte{'x'});
    try {
        (void)parse_id_block(junk);
        FAIL();
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), errc::not_an_mdf_file);
    }
    EXPECT_THROW((void)parse_id_block(std::span(junk).first(10)), Error);
}

TEST(IdBlock, ParsesFields)
{
    const Mdf4Builder b(430);
    const auto id = parse_id_block(b.bytes());
    EXPECT_EQ(id.version, 430);
    EXPECT_EQ(id.version_string, "4.30");
    EXPECT_EQ(id.program_id, "mdftest");
    EXPECT_TRUE(id.is_finalized());
}

} // namespace
} // namespace mdf::detail
