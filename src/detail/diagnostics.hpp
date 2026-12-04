//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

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
    explicit Diagnostics(Logger* logger = nullptr) noexcept : m_logger(logger != nullptr ? logger : &NullLogger()) {}

    [[nodiscard]] Logger& GetLogger() const noexcept { return *m_logger; }
    [[nodiscard]] bool Enabled() const noexcept { return m_logger != &NullLogger(); }

    void Log(Severity severity, const LogContext& context, std::string_view message) const
    {
        m_logger->Log(severity, message, context);
    }

    template <typename... Args>
    void Debug(const LogContext& context, std::format_string<Args...> fmt, Args&&... args) const
    {
        Emit(Severity::Debug, context, fmt, std::forward<Args>(args)...);
    }

    template <typename... Args>
    void Info(const LogContext& context, std::format_string<Args...> fmt, Args&&... args) const
    {
        Emit(Severity::Info, context, fmt, std::forward<Args>(args)...);
    }

    template <typename... Args>
    void Warning(const LogContext& context, std::format_string<Args...> fmt, Args&&... args) const
    {
        Emit(Severity::Warning, context, fmt, std::forward<Args>(args)...);
    }

    template <typename... Args>
    void Error(const LogContext& context, std::format_string<Args...> fmt, Args&&... args) const
    {
        Emit(Severity::Error, context, fmt, std::forward<Args>(args)...);
    }

private:
    template <typename... Args>
    void Emit(Severity severity, const LogContext& context, std::format_string<Args...> fmt, Args&&... args) const
    {
        if (!Enabled()) {
            return;
        }
        const std::string message = std::format(fmt, std::forward<Args>(args)...);
        m_logger->Log(severity, message, context);
    }

    Logger* m_logger;
};

} // namespace mdf::detail
