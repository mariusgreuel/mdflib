//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <mdf/logger.hpp>

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mdf::test {

/// Logger that records all messages for inspection in tests.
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
        const std::scoped_lock lock(m_mutex);
        entries.push_back({severity, std::string(message), std::string(context.blockId), context.fileOffset});
    }

    /// Number of entries with at least `min` severity whose message contains `text`.
    [[nodiscard]] std::size_t Count(std::string_view text, Severity min = Severity::Debug) const
    {
        std::size_t n = 0;
        for (const auto& e : entries) {
            if (e.severity >= min && e.message.find(text) != std::string::npos) {
                ++n;
            }
        }
        return n;
    }

    [[nodiscard]] std::size_t CountAtLeast(Severity min) const { return Count("", min); }

    std::vector<Entry> entries;

private:
    std::mutex m_mutex;
};

} // namespace mdf::test
