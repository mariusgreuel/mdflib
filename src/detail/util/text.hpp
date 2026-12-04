//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Conversion of MDF string encodings to UTF-8.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mdf::detail {

enum class TextEncoding
{
    Latin1, ///< ISO-8859-1
    Utf8,
    Utf16Le,
    Utf16Be,
    Bom,         ///< determined by a leading byte order mark; UTF-8 if none
    Windows1252, ///< code page 1252 (Latin-1 superset; usual for MDF 3 texts)
};

/// Decodes a (possibly NUL-terminated or NUL-padded) string to UTF-8. The
/// string ends at the first NUL character (one byte for Latin-1/UTF-8, one
/// code unit for UTF-16). A byte order mark is removed. Invalid UTF-16 is
/// replaced by U+FFFD; UTF-8 input is passed through unchanged.
[[nodiscard]] std::string DecodeText(std::span<const std::byte> data, TextEncoding encoding);

/// Appends the UTF-8 encoding of a Unicode code point.
void AppendUtf8(std::string& out, std::uint32_t code_point);

} // namespace mdf::detail

namespace mdf::detail {

/// Encodes UTF-8 text in `encoding`. Invalid UTF-8 becomes U+FFFD; characters
/// outside Latin-1 become '?'. TextEncoding::Bom writes UTF-8 with a BOM. No
/// terminating NUL is appended.
[[nodiscard]] std::vector<std::byte> EncodeText(std::string_view utf8, TextEncoding encoding);

/// Length of the longest prefix of `encoded` (produced by EncodeText) that is
/// at most `max_bytes` long and does not split a character.
[[nodiscard]] std::size_t TruncatedLength(std::span<const std::byte> encoded, std::size_t max_bytes,
                                          TextEncoding encoding) noexcept;

} // namespace mdf::detail
