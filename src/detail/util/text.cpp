//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/util/text.hpp"

#include <initializer_list>

namespace mdf::detail {

namespace {

constexpr std::uint32_t replacement_character = 0xFFFD;

/// Code points of bytes 0x80..0x9F in code page 1252. The five undefined
/// bytes map to the C1 control of the same value, as Windows does.
constexpr std::uint16_t cp1252_high[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0x008D, 0x017D, 0x008F, 0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
    0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};

std::uint32_t FromCp1252(std::uint8_t c) noexcept
{
    return c >= 0x80U && c < 0xA0U ? cp1252_high[c - 0x80U] : c;
}

/// Byte for a code point in code page 1252, or '?' if not representable.
std::uint8_t ToCp1252(std::uint32_t cp) noexcept
{
    if (cp < 0x80U || (cp >= 0xA0U && cp <= 0xFFU)) {
        return static_cast<std::uint8_t>(cp);
    }
    for (std::uint8_t i = 0; i < 32U; ++i) {
        if (cp1252_high[i] == cp) {
            return static_cast<std::uint8_t>(0x80U + i);
        }
    }
    return '?';
}

std::uint8_t ByteAt(std::span<const std::byte> data, std::size_t i) noexcept
{
    return static_cast<std::uint8_t>(data[i]);
}

std::string DecodeUtf16(std::span<const std::byte> data, bool big_endian)
{
    std::string out;
    out.reserve(data.size() / 2U);
    const std::size_t units = data.size() / 2U;
    const auto unit_at = [&](std::size_t i) -> std::uint32_t {
        const std::uint32_t a = ByteAt(data, 2U * i);
        const std::uint32_t b = ByteAt(data, 2U * i + 1U);
        return big_endian ? (a << 8U) | b : (b << 8U) | a;
    };
    for (std::size_t i = 0; i < units; ++i) {
        const std::uint32_t u = unit_at(i);
        if (u == 0) {
            break;
        }
        if (u >= 0xD800U && u <= 0xDBFFU) { // high surrogate
            if (i + 1U < units) {
                const std::uint32_t low = unit_at(i + 1U);
                if (low >= 0xDC00U && low <= 0xDFFFU) {
                    AppendUtf8(out, 0x10000U + ((u - 0xD800U) << 10U) + (low - 0xDC00U));
                    ++i;
                    continue;
                }
            }
            AppendUtf8(out, replacement_character);
        } else if (u >= 0xDC00U && u <= 0xDFFFU) { // lone low surrogate
            AppendUtf8(out, replacement_character);
        } else {
            AppendUtf8(out, u);
        }
    }
    return out;
}

std::string DecodeSingleByte(std::span<const std::byte> data, TextEncoding encoding)
{
    std::string out;
    out.reserve(data.size());
    for (const std::byte b : data) {
        const auto c = static_cast<std::uint8_t>(b);
        if (c == 0) {
            break;
        }
        if (encoding == TextEncoding::Latin1) {
            AppendUtf8(out, c);
        } else if (encoding == TextEncoding::Windows1252) {
            AppendUtf8(out, FromCp1252(c));
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

} // namespace

void AppendUtf8(std::string& out, std::uint32_t cp)
{
    if (cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
        cp = replacement_character;
    }
    if (cp < 0x80U) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800U) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp < 0x10000U) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

std::string DecodeText(std::span<const std::byte> data, TextEncoding encoding)
{
    const auto has_prefix = [&](std::initializer_list<std::uint8_t> prefix) {
        if (data.size() < prefix.size()) {
            return false;
        }
        std::size_t i = 0;
        for (const auto p : prefix) {
            if (ByteAt(data, i++) != p) {
                return false;
            }
        }
        return true;
    };

    if (encoding == TextEncoding::Bom) {
        if (has_prefix({0xFF, 0xFE})) {
            return DecodeUtf16(data.subspan(2), false);
        }
        if (has_prefix({0xFE, 0xFF})) {
            return DecodeUtf16(data.subspan(2), true);
        }
        encoding = TextEncoding::Utf8;
    }

    switch (encoding) {
    case TextEncoding::Latin1:
    case TextEncoding::Windows1252:
        return DecodeSingleByte(data, encoding);
    case TextEncoding::Utf8:
        return DecodeSingleByte(has_prefix({0xEF, 0xBB, 0xBF}) ? data.subspan(3) : data, encoding);
    case TextEncoding::Utf16Le:
        return DecodeUtf16(has_prefix({0xFF, 0xFE}) ? data.subspan(2) : data, false);
    case TextEncoding::Utf16Be:
        return DecodeUtf16(has_prefix({0xFE, 0xFF}) ? data.subspan(2) : data, true);
    case TextEncoding::Bom:
        break;
    }
    return {};
}

} // namespace mdf::detail

namespace mdf::detail {

namespace {

/// Decodes the UTF-8 sequence at s[i] and advances i; invalid -> U+FFFD.
std::uint32_t NextCodePoint(std::string_view s, std::size_t& i) noexcept
{
    const auto byte = [&](std::size_t k) { return static_cast<std::uint8_t>(s[k]); };
    const std::uint8_t c = byte(i);
    std::size_t length = 0;
    std::uint32_t cp = 0;
    if (c < 0x80U) {
        ++i;
        return c;
    }
    if ((c & 0xE0U) == 0xC0U) {
        length = 2;
        cp = c & 0x1FU;
    } else if ((c & 0xF0U) == 0xE0U) {
        length = 3;
        cp = c & 0x0FU;
    } else if ((c & 0xF8U) == 0xF0U) {
        length = 4;
        cp = c & 0x07U;
    } else {
        ++i;
        return replacement_character;
    }
    if (i + length > s.size()) {
        ++i;
        return replacement_character;
    }
    for (std::size_t k = 1; k < length; ++k) {
        const std::uint8_t cc = byte(i + k);
        if ((cc & 0xC0U) != 0x80U) {
            ++i;
            return replacement_character;
        }
        cp = (cp << 6U) | (cc & 0x3FU);
    }
    i += length;
    const bool overlong = (length == 2 && cp < 0x80U) || (length == 3 && cp < 0x800U) || (length == 4 && cp < 0x10000U);
    if (overlong || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
        return replacement_character;
    }
    return cp;
}

void PushUnit(std::vector<std::byte>& out, std::uint32_t unit, bool big_endian)
{
    const auto hi = static_cast<std::byte>(unit >> 8U);
    const auto lo = static_cast<std::byte>(unit & 0xFFU);
    out.push_back(big_endian ? hi : lo);
    out.push_back(big_endian ? lo : hi);
}

} // namespace

std::vector<std::byte> EncodeText(std::string_view utf8, TextEncoding encoding)
{
    std::vector<std::byte> out;
    out.reserve(utf8.size() + 3U);
    if (encoding == TextEncoding::Bom) {
        out.insert(out.end(), {std::byte{0xEF}, std::byte{0xBB}, std::byte{0xBF}});
        encoding = TextEncoding::Utf8;
    }
    for (std::size_t i = 0; i < utf8.size();) {
        const std::uint32_t cp = NextCodePoint(utf8, i);
        switch (encoding) {
        case TextEncoding::Latin1:
            out.push_back(static_cast<std::byte>(cp <= 0xFFU ? cp : '?'));
            break;
        case TextEncoding::Windows1252:
            out.push_back(static_cast<std::byte>(ToCp1252(cp)));
            break;
        case TextEncoding::Utf8: {
            std::string s;
            AppendUtf8(s, cp);
            for (const char ch : s) {
                out.push_back(static_cast<std::byte>(ch));
            }
            break;
        }
        case TextEncoding::Utf16Le:
        case TextEncoding::Utf16Be: {
            const bool be = encoding == TextEncoding::Utf16Be;
            if (cp >= 0x10000U) {
                const std::uint32_t v = cp - 0x10000U;
                PushUnit(out, 0xD800U + (v >> 10U), be);
                PushUnit(out, 0xDC00U + (v & 0x3FFU), be);
            } else {
                PushUnit(out, cp, be);
            }
            break;
        }
        case TextEncoding::Bom:
            break;
        }
    }
    return out;
}

std::size_t TruncatedLength(std::span<const std::byte> encoded, std::size_t max_bytes, TextEncoding encoding) noexcept
{
    if (encoded.size() <= max_bytes) {
        return encoded.size();
    }
    std::size_t n = max_bytes;
    switch (encoding) {
    case TextEncoding::Latin1:
    case TextEncoding::Windows1252:
        return n;
    case TextEncoding::Utf8:
    case TextEncoding::Bom:
        // Back off over continuation bytes of a split sequence.
        while (n > 0 && (static_cast<std::uint8_t>(encoded[n]) & 0xC0U) == 0x80U) {
            --n;
        }
        return n;
    case TextEncoding::Utf16Le:
    case TextEncoding::Utf16Be: {
        n &= ~std::size_t{1};
        if (n >= 2) {
            const bool be = encoding == TextEncoding::Utf16Be;
            const auto unit = static_cast<std::uint32_t>(
                be ? (static_cast<std::uint8_t>(encoded[n - 2]) << 8U) | static_cast<std::uint8_t>(encoded[n - 1])
                   : (static_cast<std::uint8_t>(encoded[n - 1]) << 8U) | static_cast<std::uint8_t>(encoded[n - 2]));
            if (unit >= 0xD800U && unit <= 0xDBFFU) {
                n -= 2; // do not keep a lone high surrogate
            }
        }
        return n;
    }
    }
    return n;
}

} // namespace mdf::detail
