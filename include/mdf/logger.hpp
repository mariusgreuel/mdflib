#pragma once

#include <mdf/export.hpp>

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string_view>

namespace mdf {

enum class Severity
{
    debug,
    info,
    warning,
    error,
};

[[nodiscard]] MDF_API std::string_view to_string(Severity severity) noexcept;

/// Where in the file a diagnostic originates.
struct LogContext
{
    std::string_view block_id{};                ///< e.g. "##CN" or "CN"; empty if unknown
    std::optional<std::uint64_t> file_offset{}; ///< file position, if known
};

/// Receives non-fatal diagnostics (unknown blocks, recoverable format
/// violations, fallbacks). Implementations must be thread-safe: a file may be
/// read from several threads at once.
class MDF_API Logger
{
public:
    virtual ~Logger();
    virtual void log(Severity severity, std::string_view message, const LogContext& context) = 0;

protected:
    Logger() = default;
    Logger(const Logger&) = default;
    Logger& operator=(const Logger&) = default;
};

/// A logger that discards everything. Used when no logger is supplied.
[[nodiscard]] MDF_API Logger& null_logger() noexcept;

/// Writes "<severity>: <message> [<block> @ 0x<offset>]" lines to a stream.
/// Messages below the minimum severity are dropped. Output is serialised.
class MDF_API StreamLogger final : public Logger
{
public:
    explicit StreamLogger(std::ostream& stream, Severity min_severity = Severity::warning) noexcept;

    void log(Severity severity, std::string_view message, const LogContext& context) override;

    [[nodiscard]] Severity min_severity() const noexcept { return min_severity_; }

private:
    std::ostream* stream_;
    Severity min_severity_;
};

} // namespace mdf
