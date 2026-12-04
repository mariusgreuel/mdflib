//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <mdf/logger.hpp>

#include <format>
#include <mutex>
#include <ostream>
#include <string>

namespace mdf {

namespace {

class DiscardingLogger final : public Logger
{
public:
    void Log(Severity, std::string_view, const LogContext&) override {}
};

// Shared by all StreamLogger instances: they usually target std::clog/cerr,
// and a process-wide lock keeps lines from interleaving.
std::mutex& StreamLoggerMutex()
{
    static std::mutex mutex;
    return mutex;
}

} // namespace

std::string_view ToString(Severity severity) noexcept
{
    switch (severity) {
    case Severity::Debug:
        return "debug";
    case Severity::Info:
        return "info";
    case Severity::Warning:
        return "warning";
    case Severity::Error:
        return "error";
    }
    return "unknown";
}

Logger::~Logger() = default;

Logger& NullLogger() noexcept
{
    static DiscardingLogger logger;
    return logger;
}

StreamLogger::StreamLogger(std::ostream& stream, Severity min_severity) noexcept
    : m_stream(&stream), m_minSeverity(min_severity)
{}

void StreamLogger::Log(Severity severity, std::string_view message, const LogContext& context)
{
    if (severity < m_minSeverity) {
        return;
    }

    std::string line = std::format("{}: {}", ToString(severity), message);
    if (!context.blockId.empty() && context.fileOffset) {
        line += std::format(" [{} @ 0x{:X}]", context.blockId, *context.fileOffset);
    } else if (!context.blockId.empty()) {
        line += std::format(" [{}]", context.blockId);
    } else if (context.fileOffset) {
        line += std::format(" [@ 0x{:X}]", *context.fileOffset);
    }
    line += '\n';

    const std::scoped_lock lock(StreamLoggerMutex());
    *m_stream << line << std::flush;
}

} // namespace mdf
