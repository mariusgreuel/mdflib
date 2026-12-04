//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <mdf/export.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <system_error>
#include <type_traits>

namespace mdf {

/// Error codes raised by mdflib itself. Errors reported by the operating
/// system keep their original std::error_code (std::system_category() or
/// std::generic_category()); they are never translated into these values.
enum class errc
{
    IoError = 1,        ///< I/O failure for which no OS error code is available
    NotAnMdfFile,       ///< File identification does not match MDF
    UnsupportedVersion, ///< MDF version cannot be processed
    FormatError,        ///< Structurally invalid content
    TruncatedFile,      ///< Access beyond the end of the file
    InvalidLink,        ///< Link points outside the file or to an unexpected block
    UnsupportedFeature, ///< Valid MDF, but not supported by mdflib
    DecompressionError, ///< Compressed data could not be decoded
    InvalidArgument,    ///< Invalid argument passed to an mdflib API
    OutOfRange,         ///< Index or sample range outside the valid range
    OperationCancelled, ///< Cancellation was requested via std::stop_token
};

/// The error category for mdf::errc.
[[nodiscard]] MDF_API const std::error_category& MdfCategory() noexcept;

[[nodiscard]] inline std::error_code make_error_code(errc e) noexcept
{
    return {static_cast<int>(e), MdfCategory()};
}

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4275) // non dll-interface base class std::system_error
#endif

/// Exception thrown by mdflib on fatal errors.
class MDF_API Error : public std::system_error
{
public:
    Error(std::error_code ec, const std::string& message);
    Error(std::error_code ec, const std::string& message, std::uint64_t file_offset);

    /// File position associated with the error, if known.
    [[nodiscard]] std::optional<std::uint64_t> FileOffset() const noexcept
    {
        return m_hasFileOffset ? std::optional<std::uint64_t>(m_fileOffset) : std::nullopt;
    }

private:
    // Plain members (not std::optional) keep the exported class ABI simple.
    std::uint64_t m_fileOffset = 0;
    bool m_hasFileOffset = false;
};

/// Thrown when an operation stops because cancellation was requested.
class MDF_API OperationCancelled : public Error
{
public:
    OperationCancelled();
};

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

} // namespace mdf

template <>
struct std::is_error_code_enum<mdf::errc> : std::true_type
{
};
