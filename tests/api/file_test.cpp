// Tests of the public metadata API. Files are assembled with the test-only
// Mdf4Builder (header-only, no library internals are linked).

#include "support/mdf4_builder.hpp"
#include "support/recording_logger.hpp"
#include "support/temp_file.hpp"

#include <mdf/mdf.hpp>

#include <gtest/gtest.h>

#include <chrono>

namespace {

using mdf::test::Mdf4Builder;
using mdf::test::RecordingLogger;
using mdf::test::TempFile;

std::vector<std::byte> sample_file()
{
    Mdf4Builder b(410);
    const auto hd_md = b.md("<HDcomment><TX>Road test</TX><common_properties>"
                            "<e name=\"author\">Jane</e><e name=\"department\">R&amp;D</e>"
                            "<e name=\"project\">P1</e><e name=\"subject\">Car 7</e><e name=\"custom\">x</e>"
                            "</common_properties></HDcomment>");
    const auto fh = b.fh({.comment = b.md("<FHcomment><TX>init</TX><tool_id>mdftest</tool_id>"
                                          "<tool_vendor>ACME</tool_vendor><tool_version>2.1</tool_version>"
                                          "<user_name>jd</user_name></FHcomment>"),
                          .time_ns = 1'000});
    const auto si = b.si({.name = b.tx("ECU"), .path = b.tx("CAN1"), .type = 1, .bus_type = 2});

    const auto cc_time = b.cc({.unit = b.tx("s"), .type = 1, .values = {0.0, 0.001}});
    const auto cc_inner = b.cc({.type = 1, .values = {0.0, 1.0}});
    const auto cc_states =
        b.cc({.name = b.tx("states"), .refs = {b.tx("Off"), b.tx("On"), cc_inner}, .type = 7, .values = {0, 1}});
    const auto cc_formula = b.cc({.refs = {b.tx("X*2+1")}, .type = 3});

    const auto cn_flag = b.cn({.name = b.tx("Flag"), .conversion = cc_states, .byte_offset = 10, .bit_count = 1});
    const auto cn_calc = b.cn({.name = b.tx("Calc"), .conversion = cc_formula, .unit = b.tx("Nm"),
                               .data_type = 2, .byte_offset = 12, .bit_count = 32});
    const auto cn_speed = b.cn({.name = b.tx("Speed"), .source = si, .unit = b.tx("km/h"),
                                .comment = b.md("<CNcomment><TX>vehicle speed</TX></CNcomment>"), .data_type = 4,
                                .byte_offset = 8, .bit_count = 32, .flags = 0x02 | 0x04, .inval_bit_pos = 0,
                                .precision = 1});
    const auto cn_time = b.cn({.name = b.tx("time"), .conversion = cc_time, .type = 2, .sync_type = 1,
                               .data_type = 0, .bit_count = 64});
    b.chain({cn_time, cn_speed, cn_flag, cn_calc});

    const auto cg2 = b.cg({.acq_name = b.tx("Empty")});
    const auto cg1 = b.cg({.next = cg2, .cn_first = cn_time, .acq_name = b.tx("10ms"), .acq_source = si,
                           .record_id = 1, .cycle_count = 500, .data_bytes = 16, .inval_bytes = 1});
    const auto dg2 = b.dg({.comment = b.tx("second")});
    const auto dg1 = b.dg({.next = dg2, .cg_first = cg1, .comment = b.tx("first"), .record_id_size = 1});

    b.header({.dg_first = dg1, .fh_first = fh, .comment = hd_md, .start_time_ns = 1'700'000'000'000'000'001ULL,
              .tz_offset_min = 60, .dst_offset_min = 60, .time_flags = 0x03, .flags = 0x02,
              .start_distance = 12.5});
    return b.bytes();
}

class FileApiTest : public testing::Test
{
protected:
    TempFile file_{sample_file(), ".mf4"};
};

TEST_F(FileApiTest, FileLevelInformation)
{
    const auto f = mdf::File::open(file_.path());
    EXPECT_EQ(f.path(), file_.path());
    EXPECT_EQ(f.version(), mdf::Version{410});
    EXPECT_EQ(f.version().major_number(), 4U);
    EXPECT_EQ(f.version().minor_number(), 10U);
    EXPECT_EQ(f.version_string(), "4.10");
    EXPECT_EQ(f.program_id(), "mdftest");
    EXPECT_TRUE(f.is_finalized());
    EXPECT_EQ(f.unfinalized_flags(), 0);
}

TEST_F(FileApiTest, Header)
{
    const auto f = mdf::File::open(file_.path());
    const auto h = f.header();
    EXPECT_EQ(h.start_time().time_since_epoch(), std::chrono::nanoseconds(1'700'000'000'000'000'001LL));
    EXPECT_TRUE(h.is_local_time());
    EXPECT_EQ(h.timezone_offset(), std::chrono::minutes(60));
    EXPECT_EQ(h.dst_offset(), std::chrono::minutes(60));
    EXPECT_FALSE(h.start_angle().has_value());
    EXPECT_EQ(h.start_distance(), 12.5);
    EXPECT_EQ(h.comment(), "Road test");
    EXPECT_EQ(h.author(), "Jane");
    EXPECT_EQ(h.department(), "R&D");
    EXPECT_EQ(h.project(), "P1");
    EXPECT_EQ(h.subject(), "Car 7");
    EXPECT_EQ(h.property("custom"), "x");
    EXPECT_FALSE(h.property("missing").has_value());
}

TEST_F(FileApiTest, History)
{
    const auto f = mdf::File::open(file_.path());
    const auto history = f.history();
    ASSERT_EQ(history.size(), 1U);
    EXPECT_EQ(history[0].time().time_since_epoch(), std::chrono::nanoseconds(1000));
    EXPECT_FALSE(history[0].timezone_offset().has_value());
    EXPECT_EQ(history[0].comment(), "init");
    EXPECT_EQ(history[0].tool_id(), "mdftest");
    EXPECT_EQ(history[0].tool_vendor(), "ACME");
    EXPECT_EQ(history[0].tool_version(), "2.1");
    EXPECT_EQ(history[0].user_name(), "jd");
}

TEST_F(FileApiTest, GroupsAndChannels)
{
    const auto f = mdf::File::open(file_.path());
    ASSERT_EQ(f.data_group_count(), 2U);
    const auto groups = f.data_groups();
    ASSERT_EQ(groups.size(), 2U);
    EXPECT_EQ(groups[0].comment(), "first");
    EXPECT_EQ(groups[0].record_id_size(), 1U);
    EXPECT_FALSE(groups[0].is_sorted());
    EXPECT_TRUE(groups[1].is_sorted());
    EXPECT_EQ(groups[1].channel_group_count(), 0U);

    const auto cg = groups[0].channel_group(0);
    EXPECT_EQ(cg.name(), "10ms");
    EXPECT_EQ(cg.record_id(), 1U);
    EXPECT_EQ(cg.sample_count(), 500U);
    EXPECT_EQ(cg.data_bytes(), 16U);
    EXPECT_EQ(cg.invalidation_bytes(), 1U);
    EXPECT_FALSE(cg.is_variable_length());
    ASSERT_TRUE(cg.source().has_value());
    EXPECT_EQ(cg.source()->name(), "ECU");
    EXPECT_EQ(groups[0].channel_group(1).channel_count(), 0U);

    ASSERT_EQ(cg.channel_count(), 4U);
    const auto names = [&] {
        std::vector<std::string> n;
        for (const auto& ch : cg.channels()) {
            n.emplace_back(ch.name());
        }
        return n;
    }();
    EXPECT_EQ(names, (std::vector<std::string>{"time", "Speed", "Flag", "Calc"}));

    const auto master = cg.master();
    ASSERT_TRUE(master.has_value());
    EXPECT_EQ(master->name(), "time");
    EXPECT_TRUE(master->is_master());
    EXPECT_EQ(master->type(), mdf::ChannelType::master);
    EXPECT_EQ(master->sync_type(), mdf::SyncType::time);
    EXPECT_EQ(master->unit(), "s") << "falls back to the conversion unit";

    const auto speed = cg.find_channel("Speed");
    ASSERT_TRUE(speed.has_value());
    EXPECT_EQ(speed->unit(), "km/h");
    EXPECT_EQ(speed->comment(), "vehicle speed");
    EXPECT_NE(speed->comment_xml().find("CNcomment"), std::string_view::npos);
    EXPECT_EQ(speed->data_type(), mdf::DataType::float_le);
    EXPECT_EQ(speed->byte_offset(), 8U);
    EXPECT_EQ(speed->bit_count(), 32U);
    EXPECT_TRUE(speed->has_invalidation_bit());
    EXPECT_FALSE(speed->all_values_invalid());
    EXPECT_EQ(speed->precision(), 1);
    EXPECT_FALSE(speed->value_range().has_value());
    EXPECT_FALSE(speed->conversion().has_value());
    ASSERT_TRUE(speed->source().has_value());
    EXPECT_EQ(speed->source()->path(), "CAN1");
    EXPECT_EQ(speed->source()->type(), mdf::SourceType::ecu);
    EXPECT_EQ(speed->source()->bus_type(), mdf::BusType::can);

    EXPECT_FALSE(cg.find_channel("nope").has_value());
    EXPECT_EQ(f.find_channel("Calc")->unit(), "Nm");
    EXPECT_FALSE(f.find_channel("nope").has_value());
}

TEST_F(FileApiTest, Conversions)
{
    const auto f = mdf::File::open(file_.path());
    const auto flag = f.find_channel("Flag")->conversion();
    ASSERT_TRUE(flag.has_value());
    EXPECT_EQ(flag->type(), mdf::ConversionType::value_to_text);
    EXPECT_EQ(flag->name(), "states");
    ASSERT_EQ(flag->values().size(), 2U);
    ASSERT_EQ(flag->reference_count(), 3U);
    EXPECT_EQ(flag->reference_text(0), "Off");
    EXPECT_EQ(flag->reference_text(1), "On");
    EXPECT_FALSE(flag->reference_text(2).has_value());
    const auto inner = flag->reference_conversion(2);
    ASSERT_TRUE(inner.has_value());
    EXPECT_EQ(inner->type(), mdf::ConversionType::linear);
    EXPECT_FALSE(flag->reference_conversion(0).has_value());
    EXPECT_FALSE(flag->reference_text(99).has_value());
    EXPECT_FALSE(flag->inverse().has_value());
    EXPECT_TRUE(flag->formula().empty());

    const auto calc = f.find_channel("Calc")->conversion();
    EXPECT_EQ(calc->type(), mdf::ConversionType::algebraic);
    EXPECT_EQ(calc->formula(), "X*2+1");
}

TEST_F(FileApiTest, OutOfRangeIndexThrows)
{
    const auto f = mdf::File::open(file_.path());
    try {
        (void)f.data_group(2);
        FAIL();
    } catch (const mdf::Error& e) {
        EXPECT_EQ(e.code(), mdf::errc::out_of_range);
    }
    EXPECT_THROW((void)f.data_group(0).channel_group(5), mdf::Error);
    EXPECT_THROW((void)f.data_group(0).channel_group(0).channel(4), mdf::Error);
}

TEST_F(FileApiTest, HandlesSurviveMove)
{
    auto f = mdf::File::open(file_.path());
    const auto ch = f.find_channel("Speed");
    const mdf::File moved = std::move(f);
    EXPECT_EQ(ch->name(), "Speed");
    EXPECT_EQ(moved.data_group_count(), 2U);
}

TEST_F(FileApiTest, AllIoModes)
{
    for (const auto mode : {mdf::IoMode::automatic, mdf::IoMode::buffered, mdf::IoMode::memory_mapped}) {
        const auto f = mdf::File::open(file_.path(), {.io_mode = mode});
        EXPECT_EQ(f.find_channel("Speed")->unit(), "km/h");
    }
}

TEST(FileApi, LoggerReceivesWarnings)
{
    Mdf4Builder b(499);
    const TempFile file(b.bytes(), ".mf4");
    RecordingLogger log;
    const auto f = mdf::File::open(file.path(), {.logger = &log});
    EXPECT_EQ(f.version().number, 499);
    EXPECT_EQ(log.count("newer", mdf::Severity::warning), 1U);
}

TEST(FileApi, RejectsUnsupportedFiles)
{
    const auto expect_code = [](const std::vector<std::byte>& bytes, mdf::errc code) {
        const TempFile file(bytes);
        try {
            (void)mdf::File::open(file.path());
            FAIL() << "expected error";
        } catch (const mdf::Error& e) {
            EXPECT_EQ(e.code(), code) << e.what();
        }
    };

    expect_code(std::vector<std::byte>(100, std::byte{'z'}), mdf::errc::not_an_mdf_file);
    expect_code({}, mdf::errc::not_an_mdf_file);
    expect_code(Mdf4Builder(330).bytes(), mdf::errc::unsupported_version);
    expect_code(Mdf4Builder(500).bytes(), mdf::errc::unsupported_version);
}

TEST(FileApi, MissingFile)
{
    const TempFile missing;
    try {
        (void)mdf::File::open(missing.path());
        FAIL();
    } catch (const mdf::Error& e) {
        EXPECT_EQ(e.code(), std::errc::no_such_file_or_directory);
    }
}

TEST(FileApi, EnumNames)
{
    EXPECT_EQ(mdf::to_string(mdf::ChannelType::virtual_master), "virtual_master");
    EXPECT_EQ(mdf::to_string(mdf::DataType::string_utf16_be), "string_utf16_be");
    EXPECT_EQ(mdf::to_string(static_cast<mdf::DataType>(200)), "unknown");
    EXPECT_EQ(mdf::to_string(mdf::ConversionType::bitfield_text), "bitfield_text");
    EXPECT_EQ(mdf::to_string(mdf::SyncType::angle), "angle");
    EXPECT_EQ(mdf::to_string(mdf::SourceType::tool), "tool");
    EXPECT_EQ(mdf::to_string(mdf::BusType::flexray), "flexray");
}

} // namespace
