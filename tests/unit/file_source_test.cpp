#include "detail/diagnostics.hpp"
#include "detail/io/file_source.hpp"

#include "support/temp_file.hpp"

#include <mdf/error.hpp>

#include <gtest/gtest.h>

#include <numeric>
#include <thread>
#include <vector>

namespace mdf::detail {
namespace {

std::vector<std::byte> make_content(std::size_t size)
{
    std::vector<std::byte> data(size);
    for (std::size_t i = 0; i < size; ++i) {
        data[i] = static_cast<std::byte>((i * 31U + 7U) & 0xFFU);
    }
    return data;
}

enum class Kind
{
    mapped,
    buffered,
    automatic,
    memory,
};

std::string kind_name(const testing::TestParamInfo<Kind>& info)
{
    switch (info.param) {
    case Kind::mapped:
        return "Mapped";
    case Kind::buffered:
        return "Buffered";
    case Kind::automatic:
        return "Automatic";
    case Kind::memory:
        return "Memory";
    }
    return "Unknown";
}

class FileSourceTest : public testing::TestWithParam<Kind>
{
protected:
    std::unique_ptr<FileSource> open(const test::TempFile& file, const std::vector<std::byte>& content) const
    {
        switch (GetParam()) {
        case Kind::mapped:
            return open_mapped_file(file.path());
        case Kind::buffered:
            return open_buffered_file(file.path());
        case Kind::automatic:
            return open_file_source(file.path(), IoMode::automatic, Diagnostics{});
        case Kind::memory:
            return make_memory_source(content);
        }
        return nullptr;
    }

    void SetUp() override
    {
        if (GetParam() == Kind::mapped && !memory_mapping_supported()) {
            GTEST_SKIP() << "memory mapping not supported";
        }
    }
};

TEST_P(FileSourceTest, ReadsAndViewsContent)
{
    const auto content = make_content(100'000);
    const test::TempFile file(content);
    const auto source = open(file, content);

    ASSERT_EQ(source->size(), content.size());

    std::vector<std::byte> buf(1000);
    source->read(12'345, buf);
    EXPECT_TRUE(std::equal(buf.begin(), buf.end(), content.begin() + 12'345));

    std::vector<std::byte> scratch;
    const auto v = source->view(99'000, 1000, scratch);
    ASSERT_EQ(v.size(), 1000U);
    EXPECT_TRUE(std::equal(v.begin(), v.end(), content.begin() + 99'000));

    if (source->is_memory_mapped()) {
        EXPECT_TRUE(scratch.empty()) << "mapped views must not copy";
    }

    // Reading the last byte and zero bytes at EOF is fine.
    std::vector<std::byte> last(1);
    source->read(content.size() - 1, last);
    EXPECT_EQ(last[0], content.back());
    EXPECT_NO_THROW(source->read(content.size(), std::span<std::byte>{}));
}

TEST_P(FileSourceTest, OutOfRangeThrowsTruncatedFile)
{
    const auto content = make_content(64);
    const test::TempFile file(content);
    const auto source = open(file, content);

    std::vector<std::byte> buf(16);
    try {
        source->read(60, buf);
        FAIL() << "expected mdf::Error";
    } catch (const Error& e) {
        EXPECT_EQ(e.code(), errc::truncated_file);
        EXPECT_EQ(e.file_offset(), 60U);
    }

    std::vector<std::byte> scratch;
    EXPECT_THROW((void)source->view(65, 0, scratch), Error);
    EXPECT_THROW((void)source->view(UINT64_MAX, 1, scratch), Error) << "overflow-safe range check";
}

TEST_P(FileSourceTest, EmptyFile)
{
    const std::vector<std::byte> content;
    const test::TempFile file(content);
    const auto source = open(file, content);

    EXPECT_EQ(source->size(), 0U);
    std::vector<std::byte> scratch;
    EXPECT_TRUE(source->view(0, 0, scratch).empty());
    std::vector<std::byte> buf(1);
    EXPECT_THROW(source->read(0, buf), Error);
}

TEST_P(FileSourceTest, ConcurrentReads)
{
    const auto content = make_content(1 << 20);
    const test::TempFile file(content);
    const auto source = open(file, content);

    std::vector<std::thread> threads;
    std::vector<int> failures(8, 0);
    for (std::size_t t = 0; t < failures.size(); ++t) {
        threads.emplace_back([&, t] {
            std::vector<std::byte> buf(4096);
            for (std::size_t i = 0; i < 200; ++i) {
                const std::size_t offset = ((t * 7919U + i * 104729U) % (content.size() - buf.size()));
                source->read(offset, buf);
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
                         testing::Values(Kind::mapped, Kind::buffered, Kind::automatic, Kind::memory), kind_name);

TEST(FileSource, MissingFileReportsOsErrorCode)
{
    const test::TempFile missing; // never written
    for (const auto mode : {IoMode::memory_mapped, IoMode::buffered, IoMode::automatic}) {
        if (mode == IoMode::memory_mapped && !memory_mapping_supported()) {
            continue;
        }
        try {
            (void)open_file_source(missing.path(), mode, Diagnostics{});
            FAIL() << "expected mdf::Error";
        } catch (const Error& e) {
            // The OS code is kept as-is; it maps to the portable condition.
            EXPECT_EQ(e.code(), std::errc::no_such_file_or_directory) << e.what();
            EXPECT_NE(e.code().category(), mdf_category());
            EXPECT_NE(std::string(e.what()).find("mdflib_test_"), std::string::npos) << "message names the file";
        }
    }
}

TEST(FileSource, DirectoryIsRejected)
{
    const auto dir = std::filesystem::temp_directory_path();
    EXPECT_THROW((void)open_buffered_file(dir), Error);
    if (memory_mapping_supported()) {
        EXPECT_THROW((void)open_mapped_file(dir), Error);
    }
}

TEST(FileSource, AutomaticModePrefersMappingOn64Bit)
{
    const auto content = make_content(10);
    const test::TempFile file(content);
    const auto source = open_file_source(file.path(), IoMode::automatic, Diagnostics{});
    EXPECT_EQ(source->is_memory_mapped(), sizeof(void*) >= 8 && memory_mapping_supported());
}

TEST(FileSource, BufferedModeNeverMaps)
{
    const auto content = make_content(10);
    const test::TempFile file(content);
    EXPECT_FALSE(open_file_source(file.path(), IoMode::buffered, Diagnostics{})->is_memory_mapped());
}

} // namespace
} // namespace mdf::detail
