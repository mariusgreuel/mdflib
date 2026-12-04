//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>

namespace mdf::test {

/// A uniquely named file in the system temp directory, deleted on destruction.
class TempFile
{
public:
    explicit TempFile(std::string_view suffix = ".bin")
    {
        static std::atomic<unsigned> counter{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        m_path = std::filesystem::temp_directory_path() /
                 ("mdflib_test_" + std::to_string(stamp) + "_" + std::to_string(counter++) + std::string(suffix));
    }

    TempFile(std::span<const std::byte> content, std::string_view suffix = ".bin") : TempFile(suffix)
    {
        Write(content);
    }

    ~TempFile()
    {
        std::error_code ec;
        std::filesystem::remove(m_path, ec);
    }

    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;

    void Write(std::span<const std::byte> content) const
    {
        std::ofstream out(m_path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(content.data()), static_cast<std::streamsize>(content.size()));
        if (!out) {
            throw std::runtime_error("cannot write temp file");
        }
    }

    [[nodiscard]] const std::filesystem::path& Path() const noexcept { return m_path; }

private:
    std::filesystem::path m_path;
};

} // namespace mdf::test
