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
    explicit ByteWriter(std::vector<std::byte>& buffer) noexcept : buffer_(&buffer) {}

    template <Loadable T>
    void write(T value)
    {
        const std::size_t pos = buffer_->size();
        buffer_->resize(pos + sizeof(T));
        store_le<T>(buffer_->data() + pos, value);
    }

    void u8(std::uint8_t v) { write(v); }
    void u16(std::uint16_t v) { write(v); }
    void u32(std::uint32_t v) { write(v); }
    void u64(std::uint64_t v) { write(v); }
    void i8(std::int8_t v) { write(v); }
    void i16(std::int16_t v) { write(v); }
    void i32(std::int32_t v) { write(v); }
    void i64(std::int64_t v) { write(v); }
    void f32(float v) { write(v); }
    void f64(double v) { write(v); }

    void bytes(std::span<const std::byte> data) { buffer_->insert(buffer_->end(), data.begin(), data.end()); }

    /// Writes exactly `width` bytes: the text truncated or NUL-padded.
    void fixed_string(std::string_view text, std::size_t width)
    {
        const std::size_t n = text.size() < width ? text.size() : width;
        const auto* p = reinterpret_cast<const std::byte*>(text.data());
        buffer_->insert(buffer_->end(), p, p + n);
        zeros(width - n);
    }

    void zeros(std::size_t n) { buffer_->resize(buffer_->size() + n, std::byte{0}); }

    /// Pads with zero bytes until size() is a multiple of `alignment`.
    void align(std::size_t alignment)
    {
        assert(alignment > 0);
        const std::size_t rem = buffer_->size() % alignment;
        if (rem != 0) {
            zeros(alignment - rem);
        }
    }

    /// Overwrites a value written earlier at byte position `pos`.
    template <Loadable T>
    void patch(std::size_t pos, T value) noexcept
    {
        assert(pos + sizeof(T) <= buffer_->size());
        store_le<T>(buffer_->data() + pos, value);
    }

    [[nodiscard]] std::size_t size() const noexcept { return buffer_->size(); }

private:
    std::vector<std::byte>* buffer_;
};

} // namespace mdf::detail
