//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <cassert>
#include <concepts>
#include <utility>

namespace mdf::detail {

/// Explicit integer conversion for values known to fit (checked in debug
/// builds). Avoids -Wuseless-cast where the types coincide on some platforms
/// (e.g. uint64_t -> size_t on 64-bit).
template <std::integral To, std::integral From>
[[nodiscard]] constexpr To NarrowCast(From value) noexcept
{
    assert(std::in_range<To>(value));
    return static_cast<To>(value);
}

} // namespace mdf::detail
