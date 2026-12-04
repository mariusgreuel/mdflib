//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <mdf/export.hpp>

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string_view>

namespace mdf {

enum class Severity
{
    Debug,
    Info,
    Warning,
    Error,
};

[[nodiscard]] MDF_API std::string_view ToString(Severity severity) noexcept;

/// Where in the file a diagnostic originates.
struct LogContext
{
    std::string_view blockId{};                ///< e.g. "##CN" or "CN"; empty if unknown
    std::optional<std::uint64_t> fileOffset{}; ///< file position, if known
};

/// Receives non-fatal diagnostics (unknown blocks, recoverable format
/// violations, fallbacks). Implementations must be thread-safe: a file may be
/// read from several threads at once.
class MDF_API Logger
{
public:
    virtual ~Logger();
    virtual void Log(Severity severity, std::string_view message, const LogContext& context) = 0;

protected:
    Logger() = default;
    Logger(const Logger&) = default;
    Logger& operator=(const Logger&) = default;
};

/// A logger that discards everything. Used when no logger is supplied.
[[nodiscard]] MDF_API Logger& NullLogger() noexcept;

/// Writes "<severity>: <message> [<block> @ 0x<offset>]" lines to a stream.
/// Messages below the minimum severity are dropped. Output is serialised.
class MDF_API StreamLogger final : public Logger
{
public:
    explicit StreamLogger(std::ostream& stream, Severity min_severity = Severity::Warning) noexcept;

    void Log(Severity severity, std::string_view message, const LogContext& context) override;

    [[nodiscard]] Severity MinSeverity() const noexcept { return m_minSeverity; }

private:
    std::ostream* m_stream;
    Severity m_minSeverity;
};

} // namespace mdf
