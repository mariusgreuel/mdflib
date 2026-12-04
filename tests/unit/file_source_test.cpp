//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <mdf/error.hpp>

#include "detail/diagnostics.hpp"
#include "detail/io/file_source.hpp"
#include "support/temp_file.hpp"

#include <gtest/gtest.h>

#include <numeric>
#include <thread>
#include <vector>

namespace mdf::detail {
namespace {

std::vector<std::byte> MakeContent(std::size_t size)
{
    std::vector<std::byte> data(size);
    for (std::size_t i = 0; i < size; ++i) {
        data[i] = static_cast<std::byte>((i * 31U + 7U) & 0xFFU);
    }
    return data;
}

enum class Kind
{
    Mapped,
    Buffered,
    Automatic,
    Memory,
};

std::string KindName(const testing::TestParamInfo<Kind>& info)
{
    switch (info.param) {
    case Kind::Mapped:
        return "Mapped";
    case Kind::Buffered:
        return "Buffered";
    case Kind::Automatic:
        return "Automatic";
    case Kind::Memory:
        return "Memory";
    }
    return "Unknown";
}

class FileSourceTest : public testing::TestWithParam<Kind>
{
protected:
    std::unique_ptr<FileSource> Open(const test::TempFile& file, const std::vector<std::byte>& content) const
    {
        switch (GetParam()) {
        case Kind::Mapped:
            return OpenMappedFile(file.Path());
        case Kind::Buffered:
            return OpenBufferedFile(file.Path());
        case Kind::Automatic:
            return OpenFileSource(file.Path(), IoMode::Automatic, Diagnostics{});
        case Kind::Memory:
            return MakeMemorySource(content);
        }
        return nullptr;
    }

    void SetUp() override
    {
        if (GetParam() == Kind::Mapped && !MemoryMappingSupported()) {
            GTEST_SKIP() << "memory mapping not supported";
        }
    }
};

TEST_P(FileSourceTest, ReadsAndViewsContent)
{
    const auto content = MakeContent(100'000);
    const test::TempFile file(content);
    const auto source = Open(file, content);

    ASSERT_EQ(source->Size(), content.size());

    std::vector<std::byte> buf(1000);
    source->Read(12'345, buf);
    EXPECT_TRUE(std::equal(buf.begin(), buf.end(), content.begin() + 12'345));

    std::vector<std::byte> scratch;
    const auto v = source->View(99'000, 1000, scratch);
    ASSERT_EQ(v.size(), 1000U);
    EXPECT_TRUE(std::equal(v.begin(), v.end(), content.begin() + 99'000));

    if (source->IsMemoryMapped()) {
        EXPECT_TRUE(scratch.empty()) << "mapped views must not copy";
    }

    // Reading the last byte and zero bytes at EOF is fine.
    std::vector<std::byte> last(1);
    source->Read(content.size() - 1, last);
    EXPECT_EQ(last[0], content.back());
    EXPECT_NO_THROW(source->Read(content.size(), std::span<std::byte>{}));
}

TEST_P(FileSourceTest, OutOfRangeThrowsTruncatedFile)
{
    const auto content = MakeContent(64);
    const test::TempFile file(content);
    const auto source = Open(file, content);

    std::vector<std::byte> buf(16);
    try {
        source->Read(60, buf);
        FAIL() << "expected mdf::Error";
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), errc::TruncatedFile);
        EXPECT_EQ(e.FileOffset(), 60U);
    }

    std::vector<std::byte> scratch;
    EXPECT_THROW((void)source->View(65, 0, scratch), Error);
    EXPECT_THROW((void)source->View(UINT64_MAX, 1, scratch), Error) << "overflow-safe range check";
}

TEST_P(FileSourceTest, EmptyFile)
{
    const std::vector<std::byte> content;
    const test::TempFile file(content);
    const auto source = Open(file, content);

    EXPECT_EQ(source->Size(), 0U);
    std::vector<std::byte> scratch;
    EXPECT_TRUE(source->View(0, 0, scratch).empty());
    std::vector<std::byte> buf(1);
    EXPECT_THROW(source->Read(0, buf), Error);
}

TEST_P(FileSourceTest, ConcurrentReads)
{
    const auto content = MakeContent(1 << 20);
    const test::TempFile file(content);
    const auto source = Open(file, content);

    std::vector<std::thread> threads;
    std::vector<int> failures(8, 0);
    for (std::size_t t = 0; t < failures.size(); ++t) {
        threads.emplace_back([&, t] {
            std::vector<std::byte> buf(4096);
            for (std::size_t i = 0; i < 200; ++i) {
                const std::size_t offset = ((t * 7919U + i * 104729U) % (content.size() - buf.size()));
                source->Read(offset, buf);
                if (!std::equal(buf.begin(), buf.end(), content.begin() + static_cast<std::ptrdiff_t>(offset))) {
                    ++failures[t];
                }
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    EXPECT_EQ(std::accumulate(failures.begin(), failures.end(), 0), 0);
}

INSTANTIATE_TEST_SUITE_P(AllSources, FileSourceTest,
                         testing::Values(Kind::Mapped, Kind::Buffered, Kind::Automatic, Kind::Memory), KindName);

TEST(FileSource, MissingFileReportsOsErrorCode)
{
    const test::TempFile missing; // never written
    for (const auto mode : {IoMode::MemoryMapped, IoMode::Buffered, IoMode::Automatic}) {
        if (mode == IoMode::MemoryMapped && !MemoryMappingSupported()) {
            continue;
        }
        try {
            (void)OpenFileSource(missing.Path(), mode, Diagnostics{});
            FAIL() << "expected mdf::Error";
        } catch (const Error& e) {
            // The OS code is kept as-is; it maps to the portable condition.
            EXPECT_EQ(e.code(), std::errc::no_such_file_or_directory) << e.what();
            EXPECT_NE(e.code().category(), MdfCategory());
            EXPECT_NE(std::string(e.what()).find("mdflib_test_"), std::string::npos) << "message names the file";
        }
    }
}

TEST(FileSource, DirectoryIsRejected)
{
    const auto dir = std::filesystem::temp_directory_path();
    EXPECT_THROW((void)OpenBufferedFile(dir), Error);
    if (MemoryMappingSupported()) {
        EXPECT_THROW((void)OpenMappedFile(dir), Error);
    }
}

TEST(FileSource, AutomaticModePrefersMappingOn64Bit)
{
    const auto content = MakeContent(10);
    const test::TempFile file(content);
    const auto source = OpenFileSource(file.Path(), IoMode::Automatic, Diagnostics{});
    EXPECT_EQ(source->IsMemoryMapped(), sizeof(void*) >= 8 && MemoryMappingSupported());
}

TEST(FileSource, BufferedModeNeverMaps)
{
    const auto content = MakeContent(10);
    const test::TempFile file(content);
    EXPECT_FALSE(OpenFileSource(file.Path(), IoMode::Buffered, Diagnostics{})->IsMemoryMapped());
}

} // namespace
} // namespace mdf::detail
