//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <mdf/error.hpp>
#include <mdf/logger.hpp>

#include "detail/diagnostics.hpp"
#include "detail/util/cancellation.hpp"

#include <gtest/gtest.h>

#include <sstream>
#include <stop_token>
#include <string>
#include <vector>

namespace mdf {
namespace {

TEST(Error, CategoryAndMessages)
{
    const std::error_code ec = errc::InvalidLink;
    EXPECT_EQ(&ec.category(), &MdfCategory());
    EXPECT_STREQ(ec.category().name(), "mdf");
    EXPECT_EQ(ec.message(), "invalid block link");
    EXPECT_EQ(std::error_code(errc::OperationCancelled), std::errc::operation_canceled);
    EXPECT_EQ(std::error_code(errc::InvalidArgument), std::errc::invalid_argument);
    EXPECT_NE(std::error_code(errc::FormatError), std::errc::invalid_argument);
}

TEST(Error, CarriesOffsetAndCode)
{
    const Error e(errc::FormatError, "bad CN block", 0xABCD);
    EXPECT_EQ(e.code(), errc::FormatError);
    EXPECT_EQ(e.FileOffset(), 0xABCDU);
    const std::string what = e.what();
    EXPECT_NE(what.find("bad CN block"), std::string::npos);
    EXPECT_NE(what.find("0xABCD"), std::string::npos);
    EXPECT_NE(what.find("invalid MDF format"), std::string::npos);

    const Error no_offset(std::error_code(5, std::system_category()), "os failure");
    EXPECT_FALSE(no_offset.FileOffset().has_value());
    EXPECT_EQ(no_offset.code().value(), 5);
}

TEST(Error, IsCatchableAsSystemError)
{
    EXPECT_THROW(throw Error(errc::IoError, "x"), std::system_error);
    EXPECT_THROW(throw OperationCancelled(), Error);
}

TEST(Cancellation, ThrowsOnlyWhenRequested)
{
    std::stop_source source;
    EXPECT_NO_THROW(detail::ThrowIfCancelled(source.get_token()));
    EXPECT_NO_THROW(detail::ThrowIfCancelled(std::stop_token{}));
    source.request_stop();
    try {
        detail::ThrowIfCancelled(source.get_token());
        FAIL() << "expected OperationCancelled";
    } catch (const OperationCancelled& e) {
        EXPECT_EQ(e.code(), errc::OperationCancelled);
    }
}

TEST(StreamLogger, FormatsAndFilters)
{
    std::ostringstream out;
    StreamLogger logger(out, Severity::Info);
    logger.Log(Severity::Debug, "hidden", {});
    logger.Log(Severity::Info, "plain", {});
    logger.Log(Severity::Warning, "unknown block", {"##XY", 0x40});
    logger.Log(Severity::Error, "only block", {"##CN", std::nullopt});
    logger.Log(Severity::Error, "only offset", {{}, 0x10});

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
        std::string blockId;
        std::optional<std::uint64_t> offset;
    };

    void Log(Severity severity, std::string_view message, const LogContext& context) override
    {
        entries.push_back({severity, std::string(message), std::string(context.blockId), context.fileOffset});
    }

    std::vector<Entry> entries;
};

TEST(Diagnostics, ForwardsFormattedMessages)
{
    RecordingLogger logger;
    const detail::Diagnostics diag(&logger);
    EXPECT_TRUE(diag.Enabled());
    diag.Warning({"##DG", 128}, "skipping {} unknown links (version {:.2f})", 3, 4.5);

    ASSERT_EQ(logger.entries.size(), 1U);
    EXPECT_EQ(logger.entries[0].severity, Severity::Warning);
    EXPECT_EQ(logger.entries[0].message, "skipping 3 unknown links (version 4.50)");
    EXPECT_EQ(logger.entries[0].blockId, "##DG");
    EXPECT_EQ(logger.entries[0].offset, 128U);
}

TEST(Diagnostics, DefaultsToNullLogger)
{
    const detail::Diagnostics diag;
    EXPECT_FALSE(diag.Enabled());
    EXPECT_EQ(&diag.GetLogger(), &NullLogger());
    EXPECT_NO_THROW(diag.Error({}, "dropped {}", 1));
}

} // namespace
} // namespace mdf
