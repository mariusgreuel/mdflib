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
        std::string block_id;
        std::optional<std::uint64_t> offset;
    };

    void log(Severity severity, std::string_view message, const LogContext& context) override
    {
        const std::scoped_lock lock(mutex_);
        entries.push_back({severity, std::string(message), std::string(context.block_id), context.file_offset});
    }

    /// Number of entries with at least `min` severity whose message contains `text`.
    [[nodiscard]] std::size_t count(std::string_view text, Severity min = Severity::debug) const
    {
        std::size_t n = 0;
        for (const auto& e : entries) {
            if (e.severity >= min && e.message.find(text) != std::string::npos) {
                ++n;
            }
        }
        return n;
    }

    [[nodiscard]] std::size_t count_at_least(Severity min) const { return count("", min); }

    std::vector<Entry> entries;

private:
    std::mutex mutex_;
};

} // namespace mdf::test
