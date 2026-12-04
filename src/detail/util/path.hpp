//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <filesystem>
#include <string>

namespace mdf::detail {

/// UTF-8 representation of a path for messages (never throws on Windows
/// for characters outside the active code page, unlike path::string()).
[[nodiscard]] inline std::string PathToUtf8(const std::filesystem::path& path)
{
    const auto u8 = path.u8string();
    return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

} // namespace mdf::detail
