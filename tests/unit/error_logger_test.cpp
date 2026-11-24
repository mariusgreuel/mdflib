#include "detail/diagnostics.hpp"
#include "detail/util/cancellation.hpp"

#include <mdf/error.hpp>
#include <mdf/logger.hpp>

#include <gtest/gtest.h>

#include <sstream>
#include <stop_token>
#include <string>
#include <vector>

namespace mdf {
namespace {

TEST(Error, CategoryAndMessages)
{
    const std::error_code ec = errc::invalid_link;
    EXPECT_EQ(&ec.category(), &mdf_category());
    EXPECT_STREQ(ec.category().name(), "mdf");
    EXPECT_EQ(ec.message(), "invalid block link");
    EXPECT_EQ(std::error_code(errc::operation_cancelled), std::errc::operation_canceled);
    EXPECT_EQ(std::error_code(errc::invalid_argument), std::errc::invalid_argument);
    EXPECT_NE(std::error_code(errc::format_error), std::errc::invalid_argument);
}

TEST(Error, CarriesOffsetAndCode)
{
    const Error e(errc::format_error, "bad CN block", 0xABCD);
    EXPECT_EQ(e.code(), errc::format_error);
    EXPECT_EQ(e.file_offset(), 0xABCDU);
    const std::string what = e.what();
    EXPECT_NE(what.find("bad CN block"), std::string::npos);
    EXPECT_NE(what.find("0xABCD"), std::string::npos);
    EXPECT_NE(what.find("invalid MDF format"), std::string::npos);

    const Error no_offset(std::error_code(5, std::system_category()), "os failure");
    EXPECT_FALSE(no_offset.file_offset().has_value());
    EXPECT_EQ(no_offset.code().value(), 5);
}

TEST(Error, IsCatchableAsSystemError)
{
    EXPECT_THROW(throw Error(errc::io_error, "x"), std::system_error);
    EXPECT_THROW(throw OperationCancelled(), Error);
}

TEST(Cancellation, ThrowsOnlyWhenRequested)
{
    std::stop_source source;
    EXPECT_NO_THROW(detail::throw_if_cancelled(source.get_token()));
    EXPECT_NO_THROW(detail::throw_if_cancelled(std::stop_token{}));
    source.request_stop();
    try {
        detail::throw_if_cancelled(source.get_token());
        FAIL() << "expected OperationCancelled";
    } catch (const OperationCancelled& e) {
        EXPECT_EQ(e.code(), errc::operation_cancelled);
    }
}

TEST(StreamLogger, FormatsAndFilters)
{
    std::ostringstream out;
    StreamLogger logger(out, Severity::info);
    logger.log(Severity::debug, "hidden", {});
    logger.log(Severity::info, "plain", {});
    logger.log(Severity::warning, "unknown block", {"##XY", 0x40});
    logger.log(Severity::error, "only block", {"##CN", std::nullopt});
    logger.log(Severity::error, "only offset", {{}, 0x10});

    EXPECT_EQ(out.str(), "info: plain\n"
                         "warning: unknown block [##XY @ 0x40]\n"
                         "error: only block [##CN]\n"
                         "error: only offset [@ 0x10]\n");
}

class RecordingLogger final : public Logger
{
public:
    struct Entry
    {
        Severity severity;
        std::string message;
        std::string block_id;
        std::optional<std::uint64_t> offset;
    };

    void log(Severity severity, std::string_view message, const LogContext& context) override
    {
        entries.push_back({severity, std::string(message), std::string(context.block_id), context.file_offset});
    }

    std::vector<Entry> entries;
};

TEST(Diagnostics, ForwardsFormattedMessages)
{
    RecordingLogger logger;
    const detail::Diagnostics diag(&logger);
    EXPECT_TRUE(diag.enabled());
    diag.warning({"##DG", 128}, "skipping {} unknown links (version {:.2f})", 3, 4.5);

    ASSERT_EQ(logger.entries.size(), 1U);
    EXPECT_EQ(logger.entries[0].severity, Severity::warning);
    EXPECT_EQ(logger.entries[0].message, "skipping 3 unknown links (version 4.50)");
    EXPECT_EQ(logger.entries[0].block_id, "##DG");
    EXPECT_EQ(logger.entries[0].offset, 128U);
}

TEST(Diagnostics, DefaultsToNullLogger)
{
    const detail::Diagnostics diag;
    EXPECT_FALSE(diag.enabled());
    EXPECT_EQ(&diag.logger(), &null_logger());
    EXPECT_NO_THROW(diag.error({}, "dropped {}", 1));
}

} // namespace
} // namespace mdf
