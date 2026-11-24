#pragma once

#include <utility>

namespace mdf::detail {

/// Constructs public handle classes, whose constructors are private.
struct Access
{
    template <typename T, typename... Args>
    [[nodiscard]] static T make(Args&&... args) noexcept
    {
        return T(std::forward<Args>(args)...);
    }
};

} // namespace mdf::detail
