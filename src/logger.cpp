#include <mdf/logger.hpp>

#include <format>
#include <mutex>
#include <ostream>
#include <string>

namespace mdf {

namespace {

class NullLogger final : public Logger
{
public:
    void log(Severity, std::string_view, const LogContext&) override {}
};

// Shared by all StreamLogger instances: they usually target std::clog/cerr,
// and a process-wide lock keeps lines from interleaving.
std::mutex& stream_logger_mutex()
{
    static std::mutex mutex;
    return mutex;
}

} // namespace

std::string_view to_string(Severity severity) noexcept
{
    switch (severity) {
    case Severity::debug:
        return "debug";
    case Severity::info:
        return "info";
    case Severity::warning:
        return "warning";
    case Severity::error:
        return "error";
    }
    return "unknown";
}

Logger::~Logger() = default;

Logger& null_logger() noexcept
{
    static NullLogger logger;
    return logger;
}

StreamLogger::StreamLogger(std::ostream& stream, Severity min_severity) noexcept
    : stream_(&stream), min_severity_(min_severity)
{}

void StreamLogger::log(Severity severity, std::string_view message, const LogContext& context)
{
    if (severity < min_severity_) {
        return;
    }

    std::string line = std::format("{}: {}", to_string(severity), message);
    if (!context.block_id.empty() && context.file_offset) {
        line += std::format(" [{} @ 0x{:X}]", context.block_id, *context.file_offset);
    } else if (!context.block_id.empty()) {
        line += std::format(" [{}]", context.block_id);
    } else if (context.file_offset) {
        line += std::format(" [@ 0x{:X}]", *context.file_offset);
    }
    line += '\n';

    const std::scoped_lock lock(stream_logger_mutex());
    *stream_ << line << std::flush;
}

} // namespace mdf
