//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include "detail/util/endian.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace mdf::detail {

/// Appends little-endian block data to a byte buffer; supports patching
/// previously written fields (e.g. links that become known later).
class ByteWriter
{
public:
    explicit ByteWriter(std::vector<std::byte>& buffer) noexcept : m_buffer(&buffer) {}

    template <Loadable T>
    void Write(T value)
    {
        const std::size_t pos = m_buffer->size();
        m_buffer->resize(pos + sizeof(T));
        StoreLe<T>(m_buffer->data() + pos, value);
    }

    void U8(std::uint8_t v) { Write(v); }
    void U16(std::uint16_t v) { Write(v); }
    void U32(std::uint32_t v) { Write(v); }
    void U64(std::uint64_t v) { Write(v); }
    void I8(std::int8_t v) { Write(v); }
    void I16(std::int16_t v) { Write(v); }
    void I32(std::int32_t v) { Write(v); }
    void I64(std::int64_t v) { Write(v); }
    void F32(float v) { Write(v); }
    void F64(double v) { Write(v); }

    void Bytes(std::span<const std::byte> data) { m_buffer->insert(m_buffer->end(), data.begin(), data.end()); }

    /// Writes exactly `width` bytes: the text truncated or NUL-padded.
    void FixedString(std::string_view text, std::size_t width)
    {
        const std::size_t n = text.size() < width ? text.size() : width;
        const auto* p = reinterpret_cast<const std::byte*>(text.data());
        m_buffer->insert(m_buffer->end(), p, p + n);
        Zeros(width - n);
    }

    void Zeros(std::size_t n) { m_buffer->resize(m_buffer->size() + n, std::byte{0}); }

    /// Pads with zero bytes until size() is a multiple of `alignment`.
    void Align(std::size_t alignment)
    {
        assert(alignment > 0);
        const std::size_t rem = m_buffer->size() % alignment;
        if (rem != 0) {
            Zeros(alignment - rem);
        }
    }

    /// Overwrites a value written earlier at byte position `pos`.
    template <Loadable T>
    void Patch(std::size_t pos, T value) noexcept
    {
        assert(pos + sizeof(T) <= m_buffer->size());
        StoreLe<T>(m_buffer->data() + pos, value);
    }

    [[nodiscard]] std::size_t Size() const noexcept { return m_buffer->size(); }

private:
    std::vector<std::byte>* m_buffer;
};

} // namespace mdf::detail
