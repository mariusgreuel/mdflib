#include <mdf/mdf.hpp>

#include <gtest/gtest.h>

#include <string>

namespace {

TEST(Version, LibraryMatchesHeaders)
{
    EXPECT_EQ(mdf::library_version(), mdf::version_string_v);
}

TEST(Version, ComponentsAreConsistent)
{
    const std::string expected = std::to_string(mdf::version_major) + "." +
                                 std::to_string(mdf::version_minor) + "." +
                                 std::to_string(mdf::version_patch);
    EXPECT_EQ(mdf::version_string_v, expected);
}

} // namespace
