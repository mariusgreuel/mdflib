//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <mdf/mdf.hpp>

#include <gtest/gtest.h>

#include <string>

namespace {

TEST(Version, LibraryMatchesHeaders)
{
    EXPECT_EQ(mdf::LibraryVersion(), mdf::version_string_v);
}

TEST(Version, ComponentsAreConsistent)
{
    const std::string expected = std::to_string(mdf::version_major) + "." + std::to_string(mdf::version_minor) + "." +
                                 std::to_string(mdf::version_patch);
    EXPECT_EQ(mdf::version_string_v, expected);
}

} // namespace
