#pragma once

#include <mdf/error.hpp>

#include <stop_token>

namespace mdf::detail {

/// Throws mdf::OperationCancelled if a stop was requested.
inline void ThrowIfCancelled(const std::stop_token& token)
{
    if (token.stop_requested()) {
        throw OperationCancelled();
    }
}

} // namespace mdf::detail
