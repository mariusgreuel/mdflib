//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <mdf/error.hpp>

#include "detail/util/endian.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace mdf::detail {

/// Bounds-checked sequential reader for block data. MDF 4 block fields are
/// always little-endian; MDF 3 block fields use the file's default byte order.
/// Reading past the end throws mdf::Error(errc::FormatError) carrying the
/// absolute file offset, computed from base_offset.
class ByteReader
{
public:
    explicit ByteReader(std::span<const std::byte> data, std::uint64_t base_offset = 0,
                        std::endian order = std::endian::little) noexcept
        : m_data(data), m_baseOffset(base_offset), m_order(order)
    {}

    template <Loadable T>
    [[nodiscard]] T Read()
    {
        Require(sizeof(T));
        const T value = Load<T>(m_data.data() + m_pos, m_order);
        m_pos += sizeof(T);
        return value;
    }

    [[nodiscard]] std::uint8_t U8() { return Read<std::uint8_t>(); }
    [[nodiscard]] std::uint16_t U16() { return Read<std::uint16_t>(); }
    [[nodiscard]] std::uint32_t U32() { return Read<std::uint32_t>(); }
    [[nodiscard]] std::uint64_t U64() { return Read<std::uint64_t>(); }
    [[nodiscard]] std::int8_t I8() { return Read<std::int8_t>(); }
    [[nodiscard]] std::int16_t I16() { return Read<std::int16_t>(); }
    [[nodiscard]] std::int32_t I32() { return Read<std::int32_t>(); }
    [[nodiscard]] std::int64_t I64() { return Read<std::int64_t>(); }
    [[nodiscard]] float F32() { return Read<float>(); }
    [[nodiscard]] double F64() { return Read<double>(); }

    /// Returns the next n bytes as a view and advances.
    [[nodiscard]] std::span<const std::byte> Bytes(std::size_t n)
    {
        Require(n);
        const auto result = m_data.subspan(m_pos, n);
        m_pos += n;
        return result;
    }

    /// Returns the next n bytes as characters (not NUL-trimmed) and advances.
    [[nodiscard]] std::string_view Chars(std::size_t n)
    {
        const auto b = Bytes(n);
        return {reinterpret_cast<const char*>(b.data()), b.size()};
    }

    void Skip(std::size_t n)
    {
        Require(n);
        m_pos += n;
    }

    void Seek(std::size_t pos)
    {
        if (pos > m_data.size()) {
            Fail(pos);
        }
        m_pos = pos;
    }

    [[nodiscard]] std::size_t Position() const noexcept { return m_pos; }
    [[nodiscard]] std::size_t Size() const noexcept { return m_data.size(); }
    [[nodiscard]] std::size_t Remaining() const noexcept { return m_data.size() - m_pos; }
    [[nodiscard]] std::uint64_t FileOffset() const noexcept { return m_baseOffset + m_pos; }

private:
    void Require(std::size_t n) const
    {
        if (n > m_data.size() - m_pos) {
            Fail(m_pos);
        }
    }

    [[noreturn]] void Fail(std::size_t pos) const
    {
        throw Error(errc::FormatError, "block data truncated", m_baseOffset + pos);
    }

    std::span<const std::byte> m_data;
    std::uint64_t m_baseOffset;
    std::endian m_order;
    std::size_t m_pos = 0;
};

} // namespace mdf::detail
