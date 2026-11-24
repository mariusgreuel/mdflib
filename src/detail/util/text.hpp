#pragma once

// Conversion of MDF string encodings to UTF-8.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace mdf::detail {

enum class TextEncoding
{
    Latin1, ///< ISO-8859-1
    Utf8,
    Utf16Le,
    Utf16Be,
    Bom, ///< determined by a leading byte order mark; UTF-8 if none
};

/// Decodes a (possibly NUL-terminated or NUL-padded) string to UTF-8. The
/// string ends at the first NUL character (one byte for Latin-1/UTF-8, one
/// code unit for UTF-16). A byte order mark is removed. Invalid UTF-16 is
/// replaced by U+FFFD; UTF-8 input is passed through unchanged.
[[nodiscard]] std::string DecodeText(std::span<const std::byte> data, TextEncoding encoding);

/// Appends the UTF-8 encoding of a Unicode code point.
void AppendUtf8(std::string& out, std::uint32_t code_point);

} // namespace mdf::detail
