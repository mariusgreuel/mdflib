#pragma once

#include <mdf/logger.hpp>

#include <format>
#include <string>
#include <utility>

namespace mdf::detail {

/// Thin front-end over mdf::Logger with std::format support. Never null:
/// falls back to the null logger. Formatting only happens if a message is
/// actually delivered to a logger other than the null logger.
class Diagnostics
{
public:
    explicit Diagnostics(Logger* logger = nullptr) noexcept : logger_(logger != nullptr ? logger : &null_logger()) {}

    [[nodiscard]] Logger& logger() const noexcept { return *logger_; }
    [[nodiscard]] bool enabled() const noexcept { return logger_ != &null_logger(); }

    void log(Severity severity, const LogContext& context, std::string_view message) const
    {
        logger_->log(severity, message, context);
    }

    template <typename... Args>
    void debug(const LogContext& context, std::format_string<Args...> fmt, Args&&... args) const
    {
        emit(Severity::debug, context, fmt, std::forward<Args>(args)...);
    }

    template <typename... Args>
    void info(const LogContext& context, std::format_string<Args...> fmt, Args&&... args) const
    {
        emit(Severity::info, context, fmt, std::forward<Args>(args)...);
    }

    template <typename... Args>
    void warning(const LogContext& context, std::format_string<Args...> fmt, Args&&... args) const
    {
        emit(Severity::warning, context, fmt, std::forward<Args>(args)...);
    }

    template <typename... Args>
    void error(const LogContext& context, std::format_string<Args...> fmt, Args&&... args) const
    {
        emit(Severity::error, context, fmt, std::forward<Args>(args)...);
    }

private:
    template <typename... Args>
    void emit(Severity severity, const LogContext& context, std::format_string<Args...> fmt, Args&&... args) const
    {
        if (!enabled()) {
            return;
        }
        const std::string message = std::format(fmt, std::forward<Args>(args)...);
        logger_->log(severity, message, context);
    }

    Logger* logger_;
};

} // namespace mdf::detail
