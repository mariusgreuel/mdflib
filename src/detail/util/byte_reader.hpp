#pragma once

#include "detail/util/endian.hpp"

#include <mdf/error.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace mdf::detail {

/// Bounds-checked sequential reader for little-endian block data (all MDF
/// block fields are little-endian, independent of the host).
/// Reading past the end throws mdf::Error(errc::format_error) carrying the
/// absolute file offset, computed from base_offset.
class ByteReader
{
public:
    explicit ByteReader(std::span<const std::byte> data, std::uint64_t base_offset = 0) noexcept
        : data_(data), base_offset_(base_offset)
    {}

    template <Loadable T>
    [[nodiscard]] T read()
    {
        require(sizeof(T));
        const T value = load_le<T>(data_.data() + pos_);
        pos_ += sizeof(T);
        return value;
    }

    [[nodiscard]] std::uint8_t u8() { return read<std::uint8_t>(); }
    [[nodiscard]] std::uint16_t u16() { return read<std::uint16_t>(); }
    [[nodiscard]] std::uint32_t u32() { return read<std::uint32_t>(); }
    [[nodiscard]] std::uint64_t u64() { return read<std::uint64_t>(); }
    [[nodiscard]] std::int8_t i8() { return read<std::int8_t>(); }
    [[nodiscard]] std::int16_t i16() { return read<std::int16_t>(); }
    [[nodiscard]] std::int32_t i32() { return read<std::int32_t>(); }
    [[nodiscard]] std::int64_t i64() { return read<std::int64_t>(); }
    [[nodiscard]] float f32() { return read<float>(); }
    [[nodiscard]] double f64() { return read<double>(); }

    /// Returns the next n bytes as a view and advances.
    [[nodiscard]] std::span<const std::byte> bytes(std::size_t n)
    {
        require(n);
        const auto result = data_.subspan(pos_, n);
        pos_ += n;
        return result;
    }

    /// Returns the next n bytes as characters (not NUL-trimmed) and advances.
    [[nodiscard]] std::string_view chars(std::size_t n)
    {
        const auto b = bytes(n);
        return {reinterpret_cast<const char*>(b.data()), b.size()};
    }

    void skip(std::size_t n)
    {
        require(n);
        pos_ += n;
    }

    void seek(std::size_t pos)
    {
        if (pos > data_.size()) {
            fail(pos);
        }
        pos_ = pos;
    }

    [[nodiscard]] std::size_t position() const noexcept { return pos_; }
    [[nodiscard]] std::size_t size() const noexcept { return data_.size(); }
    [[nodiscard]] std::size_t remaining() const noexcept { return data_.size() - pos_; }
    [[nodiscard]] std::uint64_t file_offset() const noexcept { return base_offset_ + pos_; }

private:
    void require(std::size_t n) const
    {
        if (n > data_.size() - pos_) {
            fail(pos_);
        }
    }

    [[noreturn]] void fail(std::size_t pos) const
    {
        throw Error(errc::format_error, "block data truncated", base_offset_ + pos);
    }

    std::span<const std::byte> data_;
    std::uint64_t base_offset_;
    std::size_t pos_ = 0;
};

} // namespace mdf::detail
