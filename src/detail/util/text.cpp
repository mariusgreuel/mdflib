#include "detail/util/text.hpp"

#include <initializer_list>

namespace mdf::detail {

namespace {

constexpr std::uint32_t replacement_character = 0xFFFD;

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

std::string DecodeSingleByte(std::span<const std::byte> data, bool latin1)
{
    std::string out;
    out.reserve(data.size());
    for (const std::byte b : data) {
        const auto c = static_cast<std::uint8_t>(b);
        if (c == 0) {
            break;
        }
        if (latin1) {
            AppendUtf8(out, c);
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
        return DecodeSingleByte(data, true);
    case TextEncoding::Utf8:
        return DecodeSingleByte(has_prefix({0xEF, 0xBB, 0xBF}) ? data.subspan(3) : data, false);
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
